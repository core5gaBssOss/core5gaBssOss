// ADR-1094, step A: group identities (TMGI) of multicast and broadcast services, TS 23.247 7.1.1.
// First the rules, then an application function through the real nef, nrf and mbsmf over mTLS with
// OAuth2; what the MB-SMF gave out outlives a restart of it.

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
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "TS29522_MBSTMGI.hpp"
#include "mbs_tmgi.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "tmgis.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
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

json range(const std::string& first, const std::string& last, const std::string& mnc = "70") {
    return {{"mcc", "999"}, {"mnc", mnc}, {"first_service_id", first}, {"last_service_id", last}};
}
json tmgi(const std::string& id, const std::string& mnc = "70") {
    return {{"mbsServiceId", id}, {"plmnId", {{"mcc", "999"}, {"mnc", mnc}}}};
}

class MbsmfTmgis : public ::testing::Test {
protected:
    // Four identities: two of each of two networks.
    const std::vector<mbsmf::TmgiRange> ranges_ = *mbsmf::parse_ranges(
        json::array({range("00000E", "00000F"), range("ABCDEF", "ABCDF0", "701")}));
    const mbsmf::Tmgis::Limits limits_{.lifetime = 100s, .most = 4, .most_per_consumer = 3};
    const mbsmf::Time start_{1'000'000s};
    Memory memory_;
    mbsmf::Tmgis tmgis_{memory_, ranges_, limits_};
};

TEST(MbsmfRanges, MustBeReadableAndApart) {
    EXPECT_TRUE(mbsmf::parse_ranges(json::array({range("000000", "FFFFFF")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array()).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("000002", "000001")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("1", "000001")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("00000G", "00000H")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("000001", "000002", "7")})).has_value());
    EXPECT_FALSE(mbsmf::parse_ranges(json::array({range("000001", "000005"), range("000005", "9")}))
                     .has_value());
    EXPECT_FALSE(
        mbsmf::parse_ranges(json::array({range("000001", "000005"), range("000005", "000009")}))
            .has_value());
    EXPECT_TRUE(mbsmf::parse_ranges(
                    json::array({range("000001", "000005"), range("000005", "000009", "71")}))
                    .has_value())
        << "another network";
}

TEST_F(MbsmfTmgis, AreGivenOutOnceAndAllOrNone) {
    const auto three = tmgis_.allocate("nef", 3, start_);
    ASSERT_TRUE(three.has_value());
    EXPECT_EQ(three->tmgis, json::array({tmgi("00000E"), tmgi("00000F"), tmgi("ABCDEF", "701")}));
    EXPECT_EQ(three->until, start_ + 100s);
    const auto too_many = tmgis_.allocate("nef", 1, start_);
    ASSERT_FALSE(too_many.has_value()) << "three for each consumer";
    EXPECT_EQ(too_many.error().status, 403);
    const auto none = tmgis_.allocate("mbsf", 2, start_);
    ASSERT_FALSE(none.has_value()) << "one is left";
    EXPECT_EQ(none.error().cause, "INSUFFICIENT_RESOURCES");
    EXPECT_EQ(tmgis_.in_use(start_), 3U);
    EXPECT_EQ(tmgis_.allocate("mbsf", 1, start_)->tmgis, json::array({tmgi("ABCDF0", "701")}));
    for (const int number : {0, -1, 256}) {
        EXPECT_EQ(tmgis_.allocate("other", number, start_).error().cause, "MANDATORY_IE_INCORRECT");
    }
}

TEST_F(MbsmfTmgis, EndByThemselvesUnlessTheyGetANewLifetime) {
    const auto two = tmgis_.allocate("nef", 2, start_)->tmgis;
    const auto again = tmgis_.refresh(json::array({tmgi("00000e")}), start_ + 99s);
    ASSERT_TRUE(again.has_value()) << "small letters are the same identity";
    EXPECT_EQ(again->until, start_ + 199s);
    EXPECT_EQ(again->tmgis, json::array({tmgi("00000E")}));
    EXPECT_EQ(tmgis_.in_use(start_ + 100s), 1U);
    const auto late = tmgis_.refresh(two, start_ + 101s);
    ASSERT_FALSE(late.has_value());
    EXPECT_EQ(late.error().status, 404);
    EXPECT_EQ(late.error().cause, "UNKNOWN_TMGI");
    EXPECT_EQ(tmgis_.in_use(start_ + 199s), 0U) << "the refused request changed nothing";
}

TEST_F(MbsmfTmgis, AreGivenBackAndUsedAgainAsLateAsPossible) {
    const auto two = tmgis_.allocate("nef", 2, start_)->tmgis;
    ASSERT_TRUE(tmgis_.allocate("mbsf", 1, start_).has_value());
    EXPECT_EQ(tmgis_.deallocate(json::array({two[0], tmgi("123456")}), start_)->cause,
              "UNKNOWN_TMGI");
    EXPECT_EQ(tmgis_.in_use(start_), 3U) << "all or none";
    EXPECT_FALSE(tmgis_.deallocate(json::array({two[0]}), start_).has_value());
    EXPECT_EQ(tmgis_.allocate("nef", 1, start_)->tmgis, json::array({tmgi("ABCDF0", "701")}))
        << "not the one just given back";
    tmgis_.deallocate_all("nef", start_);
    EXPECT_EQ(tmgis_.in_use(start_), 1U) << "the one of the other consumer";
}

TEST_F(MbsmfTmgis, AreKnownAfterARestart) {
    ASSERT_TRUE(tmgis_.allocate("nef", 2, start_).has_value());
    mbsmf::Tmgis later(memory_, ranges_, limits_);
    EXPECT_EQ(later.allocate("mbsf", 1, start_ + 1s)->tmgis, json::array({tmgi("ABCDEF", "701")}));
    EXPECT_FALSE(later.allocate("nef", 2, start_ + 1s).has_value()) << "it still counts them";
    EXPECT_TRUE(later.refresh(json::array({tmgi("00000E")}), start_ + 1s).has_value());
}

TEST_F(MbsmfTmgis, HaveANewLifetimeWhenTheSettingChanges) {
    tmgis_.set({.lifetime = 10s, .most = 4, .most_per_consumer = 1});
    EXPECT_EQ(tmgis_.allocate("nef", 1, start_)->until, start_ + 10s);
    EXPECT_FALSE(tmgis_.allocate("nef", 1, start_).has_value());
}

// --- which MB-SMF the NEF takes, TS 29.522 4.4.29.2.2 ---

json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}
json an_mbsmf(const std::string& address, const json& info) {
    return {
        {"nfInstanceId", address},
        {"nfStatus", "REGISTERED"},
        {"mbSmfInfo", info},
        {"nfServices",
         json::array({{{"serviceName", "nmbsmf-tmgi"},
                       {"scheme", "https"},
                       {"ipEndPoints", json::array({{{"ipv4Address", address}, {"port", 1}}})}}})}};
}

TEST(NefMbsmfSelection, TakesTheOneThatServesTheWholeArea) {
    const json found{
        {"nfInstances",
         json::array({an_mbsmf("10.0.0.1", {{"taiList", json::array({tai("000001")})}}),
                      an_mbsmf("10.0.0.2",
                               {{"taiRangeList",
                                 json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                                               {"tacRangeList",
                                                json::array({{{"start", "00000a"},
                                                              {"end", "00000F"}}})}}})}})})}};
    const auto area = [](std::vector<json> tais) { return json{{"taiList", tais}}; };
    EXPECT_EQ(*nef::mbsmf_for(found, json()), "https://10.0.0.1:1");
    EXPECT_EQ(*nef::mbsmf_for(found, area({tai("000001")})), "https://10.0.0.1:1");
    EXPECT_EQ(*nef::mbsmf_for(found, area({tai("00000B"), tai("00000f")})), "https://10.0.0.2:1");
    EXPECT_EQ(nef::mbsmf_for(found, area({tai("000001"), tai("00000B")})).error(),
              "MBS_SERVICE_AREA_TOO_LARGE");
    EXPECT_EQ(nef::mbsmf_for(found, area({tai("000077")})).error(),
              "MBS_SERVICE_AREA_NOT_SUPPORTED");
    const json cells{{"ncgiList", json::array({{{"tai", tai("000077")}, {"cellList", {}}}})}};
    EXPECT_EQ(nef::mbsmf_for(found, cells).error(), "MBS_SERVICE_AREA_NOT_SUPPORTED");
    const json everywhere{{"nfInstances", json::array({an_mbsmf("10.0.0.3", json::object())})}};
    EXPECT_EQ(*nef::mbsmf_for(everywhere, cells), "https://10.0.0.3:1") << "no list: all areas";
    EXPECT_EQ(nef::mbsmf_for({{"nfInstances", json::array()}}, json()).error(), "") << "none";
}

// --- the real programs ---

std::string clean_valkey() { // empty: there is none
    const char* env = std::getenv("MBSMF_REDIS_URL");
    const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
    try {
        sw::redis::Redis redis(url);
        std::vector<std::string> keys;
        redis.keys("mbsmf-test*", std::back_inserter(keys));
        for (const auto& key : keys) {
            redis.del(key);
        }
    } catch (const std::exception&) {
        return "";
    }
    return url;
}

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Mbsmf : public ::testing::Test {
protected:
    Mbsmf() : af_(ioc_, "127.0.0.1", 0, test_tls()) {
        af_.add_route("POST", "/over", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            told_.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        af_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Mbsmf() override {
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }

    void SetUp() override {
        const auto valkey = clean_valkey();
        if (valkey.empty()) {
            GTEST_SKIP() << "no Valkey";
        }
        settings("nef", "NEF_CONFIG_FILE", {{"store_sweep_interval_seconds", 1}});
        valkey_ = valkey;
        settings_of_mbsmf({"000001"});
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nef_.emplace(NEF_PATH);
        nf_test::wait_tcp_listening(7790);
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] { return allocate("nobody", {{"tmgiNumber", 1}}).status == 500; }, 20s))
            << "there is no MB-SMF yet";
        start_mbsmf();
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] { return allocate("nobody", {{"tmgiNumber", 1}}).status == 200; }, 20s));
    }
    void TearDown() override {
        ::unsetenv("NEF_CONFIG_FILE");
        ::unsetenv("MBSMF_CONFIG_FILE");
    }
    void settings_of_mbsmf(const std::vector<std::string>& tacs) {
        auto areas = json::array();
        for (const auto& tac : tacs) {
            areas.push_back({{"mcc", "999"}, {"mnc", "70"}, {"tac", tac}});
        }
        settings("mbsmf",
                 "MBSMF_CONFIG_FILE",
                 {{"state_name", "mbsmf-test"},
                  {"redis_url", valkey_},
                  {"tmgi_lifetime_seconds", 4},
                  {"service_areas", areas}});
    }
    void start_mbsmf() {
        mbsmf_.emplace(MBSMF_PATH);
        nf_test::wait_tcp_listening(7862);
    }
    static void settings(const std::string& nf, const char* variable, const json& more) {
        std::ifstream in(std::string(CONFIG_TEMPLATES) + "/" + nf + ".json");
        auto config = json::parse(in);
        config.merge_patch(more);
        const auto file = std::string(::testing::TempDir()) + nf + "-mbs-test.json";
        std::ofstream(file) << config.dump();
        ::setenv(variable, file.c_str(), 1);
    }

    struct Answer {
        int status = 0;
        json body;
    };
    Answer send(const std::string& method, const std::string& url, const json& body = json()) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        return resp.has_value()
                   ? Answer{static_cast<int>(resp->status), json::parse(resp->body, nullptr, false)}
                   : Answer{};
    }
    Answer allocate(const std::string& af, const json& params, const json& more = json::object()) {
        json body{{"afId", af}, {"tmgiParams", params}};
        body.update(more);
        return send("POST", "https://127.0.0.1:7790/3gpp-mbs-tmgi/v1/allocate", body);
    }
    Answer give_back(const std::string& af, const json& tmgis) {
        return send("POST",
                    "https://127.0.0.1:7790/3gpp-mbs-tmgi/v1/deallocate",
                    {{"afId", af}, {"tmgis", tmgis}});
    }
    std::vector<json> told() {
        const std::lock_guard lock(mutex_);
        return told_;
    }

    std::string valkey_;
    std::mutex mutex_;
    std::vector<json> told_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server af_;
    std::thread thread_;
    http2::Client client_{test_tls()};
    std::optional<nf_test::SpawnedProcess> nrf_, nef_, mbsmf_;
};

TEST_F(Mbsmf, AnApplicationGetsGroupIdentitiesForATime) {
    const auto given = allocate(
        "radio",
        {{"tmgiNumber", 3}},
        {{"suppFeat", "3"},
         {"notificationUri", "https://127.0.0.1:" + std::to_string(af_.local_port()) + "/over"}});
    ASSERT_EQ(given.status, 200) << given.body;
    EXPECT_NO_THROW(given.body.get<sbi_gen::TmgiAllocResponse>());
    EXPECT_EQ(given.body.at("suppFeat"), "0");
    const auto tmgis = given.body.at("tmgiInfo").at("tmgiList");
    ASSERT_EQ(tmgis.size(), 3U);
    const auto until = [](const json& answer) {
        return *sbi_core::parse_rfc3339_to_time_t(
            answer.at("tmgiInfo").at("expirationTime").get<std::string>());
    };

    // Only its own, and only what exists.
    EXPECT_EQ(allocate("other", {{"tmgiList", tmgis}}).status, 404);
    const auto stranger = give_back("other", tmgis);
    EXPECT_EQ(stranger.status, 404);
    EXPECT_EQ(stranger.body.at("cause"), "UNKNOWN_TMGI");
    EXPECT_EQ(allocate("radio", {{"tmgiNumber", 1}, {"tmgiList", tmgis}}).status, 400);
    EXPECT_EQ(allocate("radio", json::object()).status, 400);
    const auto many = allocate("radio", {{"tmgiNumber", 256}});
    EXPECT_TRUE(many.status == 403 || many.status == 400) << many.status << many.body;

    // The MB-SMF starts again and still knows them.
    mbsmf_.reset();
    start_mbsmf();
    std::this_thread::sleep_for(1100ms);
    Answer again;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            again = allocate("radio", {{"tmgiList", json::array({tmgis[0], tmgis[1]})}});
            return again.status == 200;
        },
        3s))
        << again.status << again.body;
    EXPECT_GT(until(again.body), until(given.body));
    EXPECT_EQ(give_back("radio", json::array({tmgis[1]})).status, 204);
    EXPECT_EQ(give_back("radio", json::array({tmgis[1]})).status, 404);

    // The time is over: first for the one that was not refreshed, then for the other. The one that
    // was given back is not told.
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told().size() >= 2; }, 12s));
    std::set<json> over;
    for (const auto& one : told()) {
        EXPECT_NO_THROW(one.get<sbi_gen::ExpiryNotif>());
        over.insert(one.at("tmgis").begin(), one.at("tmgis").end());
    }
    EXPECT_EQ(over, (std::set<json>{tmgis[0], tmgis[2]}));
    EXPECT_EQ(allocate("radio", {{"tmgiList", json::array({tmgis[0]})}}).status, 404);
}

TEST_F(Mbsmf, TheAreaOfTheServiceMustBeServed) {
    const auto in = [&](const json& tais) {
        return allocate("radio", {{"tmgiNumber", 1}}, {{"mbsServiceArea", {{"taiList", tais}}}});
    };
    EXPECT_EQ(in(json::array({tai("000001")})).status, 200);
    const auto half = in(json::array({tai("000001"), tai("000002")}));
    EXPECT_EQ(half.status, 403);
    EXPECT_EQ(half.body.at("cause"), "MBS_SERVICE_AREA_TOO_LARGE");
    EXPECT_EQ(in(json::array({tai("000002")})).body.at("cause"), "MBS_SERVICE_AREA_NOT_SUPPORTED");

    // The same MB-SMF with a larger area: the NRF has to let it replace its profile.
    settings_of_mbsmf({"000001", "000002"});
    mbsmf_.reset();
    start_mbsmf();
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return in(json::array({tai("000001"), tai("000002")})).status == 200; }, 10s));
}

// What another function of the core (MBSF) sees at the MB-SMF itself.
TEST_F(Mbsmf, AFunctionOfTheCoreAsksTheMbSmfItself) {
    const std::string tmgis = "https://127.0.0.1:7862/nmbsmf-tmgi/v1/tmgi";
    const auto given = send("POST", tmgis, {{"tmgiNumber", 2}});
    ASSERT_EQ(given.status, 200) << given.body;
    const auto list = given.body.at("tmgiList");
    const auto with = [&](const json& some) {
        return tmgis + "?tmgi-list=" + sbi_core::uri::encode_query_value(some.dump());
    };
    EXPECT_EQ(send("DELETE", with(json::array({list[0]}))).status, 204);
    const auto gone = send("DELETE", with(list));
    EXPECT_EQ(gone.status, 404);
    EXPECT_EQ(gone.body.at("cause"), "UNKNOWN_TMGI");
    EXPECT_EQ(send("DELETE", tmgis + "?tmgi-list=x").status, 400);
    EXPECT_EQ(send("DELETE", with(json::array())).status, 400);
    EXPECT_EQ(send("DELETE", tmgis).status, 204) << "all of the caller";
    EXPECT_EQ(send("DELETE", with(json::array({list[1]}))).status, 404);
    EXPECT_EQ(send("POST", tmgis, json::object()).status, 400);
    EXPECT_EQ(send("POST", tmgis, {{"tmgiNumber", 0}}).status, 403);
}

} // namespace
