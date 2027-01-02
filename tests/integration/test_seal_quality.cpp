// ADR-1091, step D of SEAL: quality and background data for users and for groups.

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "background.hpp"
#include "enabler_peers.hpp"
#include "groups.hpp"
#include "measurements.hpp"
#include "quality.hpp"
#include "seal_testing.hpp"
#include "spawn_guard.hpp"
#include "val_services.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace seal_testing;
using namespace std::chrono_literals;

// The core: which phone has which quality.
struct Core : seal::QualityOrders {
    tl::expected<std::string, seal::Refusal> order(const std::string& gpsi,
                                                   const seal::Quality& quality) override {
        const std::lock_guard lock(mutex);
        if (refuses.contains(gpsi)) {
            return tl::make_unexpected(seal::Refusal{.status = 403, .why = "no", .where = ""});
        }
        const auto uri = "https://nef/" + std::to_string(++last);
        there[uri] = gpsi + " " + quality.reference;
        return uri;
    }
    bool cancel(const std::string& uri) override {
        const std::lock_guard lock(mutex);
        return !away && there.erase(uri) > 0;
    }
    std::multiset<std::string> now() {
        const std::lock_guard lock(mutex);
        std::multiset<std::string> out;
        for (const auto& [uri, what] : there) {
            out.insert(what);
        }
        return out;
    }
    bool becomes(const std::multiset<std::string>& wanted) {
        return nf_test::wait_until_ready([&] { return now() == wanted; }, 5s);
    }
    std::mutex mutex;
    int last = 0;
    bool away = false;
    std::set<std::string> refuses;
    std::map<std::string, std::string> there;
};

class SealQuality : public ::testing::Test {
protected:
    SealQuality() {
        const auto setting = services_with_phones("company", "city");
        services_ = std::make_shared<const seal::ValServices>(*seal::parse_val_services(setting));
        start();
        groups_.tell([this](const auto&, const auto&, const auto&) { quality_->look_soon(); });
    }
    void start() {
        kind_.emplace(
            *seal::parse_qualities(json::array({{{"name", "video"}, {"qos_reference", "v"}},
                                                {{"name", "voice"}, {"qos_reference", "a"}}})),
            1h,
            core_);
        quality_.emplace(
            kept_,
            seal::Standing::Settings{.most = 3, .again = 50ms},
            [this] { return services_; },
            groups_,
            *kind_);
    }
    static json wanted(const std::string& quality, json who) {
        who["uniQosReq"] = quality;
        who["notifUri"] = "https://company/news";
        return who;
    }
    auto change(const std::string& id, const json& patch) {
        return quality_->change("company", id, [&](json content) {
            return seal::UserQuality::patched(std::move(content), patch);
        });
    }
    int status(const json& content, const std::string& caller = "company") {
        const auto made = quality_->create(caller, content);
        return made.has_value() ? 201 : made.error().status;
    }

    std::shared_ptr<const seal::ValServices> services_;
    Memory memory_, kept_;
    Core core_;
    seal::Groups groups_{memory_, 10, nullptr, "lan.example"};
    std::optional<seal::UserQuality> kind_;
    std::optional<seal::Standing> quality_;
};

TEST_F(SealQuality, ForOneUserAndForSeveral) {
    const json ann{{"valTgtUe", user("ann")}};
    EXPECT_EQ(status(wanted("video", ann), "stranger"), 403);
    EXPECT_EQ(status(wanted("gold", ann)), 400) << "no such quality";
    EXPECT_EQ(status(wanted("video", json::object())), 400) << "for nobody";
    EXPECT_EQ(status(wanted("video", {{"valTgtUe", user("ann")}, {"valGroupId", "g1"}})), 400);
    EXPECT_EQ(status(wanted("video", {{"valUes", {"bus-2", "bus-9"}}})), 404);
    EXPECT_TRUE(core_.now().empty());
    const auto made = quality_->create("company", wanted("video", ann));
    ASSERT_TRUE(made.has_value());
    EXPECT_TRUE(made->content.contains("duration")) << "it hears when it ends";
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v"}));

    EXPECT_EQ(quality_->read("city", made->id).error().status, 403);
    ASSERT_TRUE(change(made->id, {{"valUes", {"bus-1", "bus-2"}}}).has_value());
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v", kBus + " v"})) << "ann has the bus 1";
    ASSERT_TRUE(change(made->id, {{"uniQosReq", "voice"}}).has_value());
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " a", kBus + " a"}));
    ASSERT_TRUE(quality_->end("company", made->id).has_value());
    EXPECT_EQ(quality_->read("company", made->id).error().status, 404);
    EXPECT_TRUE(core_.becomes({}));
}

TEST_F(SealQuality, AllOrNone) {
    core_.refuses = {kBus};
    EXPECT_EQ(status(wanted("video", {{"valUes", {"bus-1", "bus-2"}}})), 403);
    EXPECT_TRUE(core_.now().empty());
    const auto made = quality_->create("company", wanted("video", {{"valUes", {"bus-1"}}}));
    ASSERT_TRUE(made.has_value());
    EXPECT_FALSE(change(made->id, {{"valUes", {"bus-1", "bus-2"}}}).has_value());
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v"})) << "the old one stays";
    EXPECT_EQ(quality_->read("company", made->id)->at("valUes"), json({"bus-1"}));
}

TEST_F(SealQuality, WhoJoinsAGroupGetsItsQuality) {
    EXPECT_EQ(status(wanted("video", {{"valGroupId", "g1"}})), 404);
    const auto made =
        groups_.create(*services_, "company", group("g1", {{"members", {user("ann")}}}));
    ASSERT_TRUE(made.has_value());
    const auto& id = made->id;
    ASSERT_EQ(status(wanted("video", {{"valGroupId", "g1"}})), 201);
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v"}));
    const auto members = [&](const json& list) {
        ASSERT_TRUE(groups_.change(*services_, "company", id, {{"members", list}}).has_value());
    };
    members({user("ann"), {{"valUeId", "bus-2"}}});
    EXPECT_TRUE(core_.becomes({kAnn + " v", kBus + " v"}));
    members({{{"valUeId", "bus-2"}}});
    EXPECT_TRUE(core_.becomes({kBus + " v"}));
    ASSERT_TRUE(groups_.remove(*services_, "company", id).has_value());
    EXPECT_TRUE(core_.becomes({})) << "no group, no quality";
}

TEST_F(SealQuality, WhatTheCoreDidNotTakeIsDoneLater) {
    const auto made = quality_->create("company", wanted("video", {{"valUes", {"bus-1"}}}));
    ASSERT_TRUE(made.has_value());
    {
        const std::lock_guard lock(core_.mutex);
        core_.away = true;
    }
    ASSERT_TRUE(quality_->end("company", made->id).has_value());
    quality_.reset();
    EXPECT_EQ(core_.now().size(), 1U);
    start(); // the server restarts
    {
        const std::lock_guard lock(core_.mutex);
        core_.away = false;
    }
    EXPECT_TRUE(core_.becomes({}));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return kept_.kept.empty(); }, 5s));
}

json offer(int id, int rating_group, double down, const std::string& start) {
    return {
        {"bdtPolicyId", id},
        {"ratingGroup", rating_group},
        {"maxDownlinkBandwidth", down},
        {"maxUplinkBandwidth", 0},
        {"timeWindow",
         {{"startTime", "2099-01-02T" + start + ":00:00Z"}, {"stopTime", "2099-01-02T23:00:00Z"}}}};
}

TEST(SealBackground, TheBestOffer) {
    const json offers{offer(1, 10, 100, "01"), offer(2, 20, 10, "02"), offer(3, 30, 1000, "03")};
    const seal::Costs costs{{10, 5}, {20, 2}};
    const auto best = [&](const json& guidance) {
        const auto one = seal::best_policy(offers, guidance, costs);
        return one.is_null() ? 0 : one.at("bdtPolicyId").get<int>();
    };
    EXPECT_EQ(best(nullptr), 2) << "the cheapest";
    EXPECT_EQ(best({{"policyType", "LOWEST_COST"}}), 2);
    EXPECT_EQ(best({{"policyType", "HIGH_THROUGHPUT_WITH_COST"}, {"cost", 5}}), 1)
        << "the fastest has no known cost";
    EXPECT_EQ(best({{"policyType", "HIGH_THROUGHPUT_WITH_COST"}, {"cost", 1}}), 0);
}

// The core: one negotiation after the other.
struct Nights : seal::BackgroundOrders {
    tl::expected<Offers, seal::Refusal>
    ask(const json& /*volume*/, const json& /*window*/, std::size_t phones) override {
        const auto uri = "bdt/" + std::to_string(++last);
        there.insert(uri);
        asked = phones;
        return Offers{.uri = uri, .reference = "ref-" + std::to_string(last), .policies = offers};
    }
    tl::expected<void, seal::Refusal> choose(const std::string& /*uri*/, std::int64_t id) override {
        chosen = id;
        return {};
    }
    tl::expected<std::string, seal::Refusal> apply(const std::string& gpsi,
                                                   const std::string& reference) override {
        const auto uri = gpsi + " " + reference;
        there.insert(uri);
        return uri;
    }
    bool cancel(const std::string& uri) override { return there.erase(uri) > 0; }

    json offers = json::array();
    int last = 0;
    std::size_t asked = 0;
    std::int64_t chosen = 0;
    std::set<std::string> there;
};

TEST(SealBackground, ATimeForTheWholeGroup) {
    const auto setting = services_with_phones("company", "city");
    const auto services =
        std::make_shared<const seal::ValServices>(*seal::parse_val_services(setting));
    Memory memory, kept;
    seal::Groups groups(memory, 10, nullptr, "lan.example");
    ASSERT_TRUE(groups
                    .create(*services,
                            "company",
                            group("g1", {{"members", {user("ann"), {{"valUeId", "bus-2"}}}}}))
                    .has_value());
    Nights core;
    seal::BackgroundData kind({{10, 5}}, core);
    seal::Standing background(
        kept, {.most = 3, .again = 1h}, [&] { return services; }, groups, kind);
    const auto of_service = setting[0].at("id").get<std::string>();
    json wanted{{"valServId", of_service},
                {"valGroupId", "g1"},
                {"dataVolUe", {{"totalVolume", 1000000}}},
                {"desiredTimeWindow",
                 {{"startTime", "2099-01-01T00:00:00Z"}, {"stopTime", "2099-01-03T00:00:00Z"}}},
                {"desiredGeoArea", json::object()},
                {"notifUri", "https://company/news"}};
    EXPECT_EQ(background.create("company", wanted).error().status, 403) << "nothing is offered";
    EXPECT_TRUE(core.there.empty()) << "what was asked is taken back";
    core.offers = {offer(4, 10, 100, "01")};
    auto wrong = wanted;
    wrong["valServId"] = "another";
    EXPECT_EQ(background.create("company", wrong).error().status, 403);
    wrong = wanted;
    wrong["desiredTimeWindow"]["stopTime"] = "2020-01-01T00:00:00Z";
    EXPECT_EQ(background.create("company", wrong).error().status, 400);

    const auto made = background.create("company", wanted);
    ASSERT_TRUE(made.has_value());
    EXPECT_EQ(core.asked, 2U);
    EXPECT_EQ(core.chosen, 4);
    EXPECT_EQ(made->content.at("grantTimeWindow"), core.offers[0].at("timeWindow"));
    EXPECT_EQ(made->content.at("bdtPolRefId"), "ref-2");
    EXPECT_EQ(core.there, (std::set<std::string>{"bdt/2", kAnn + " ref-2", kBus + " ref-2"}));
    const auto more = background.change("company", made->id, [](json content) {
        content["dataVolUe"]["totalVolume"] = 2000000;
        return content;
    });
    ASSERT_TRUE(more.has_value());
    EXPECT_EQ(more->at("bdtPolRefId"), "ref-3");
    EXPECT_EQ(core.there, (std::set<std::string>{"bdt/3", kAnn + " ref-3", kBus + " ref-3"}));
    ASSERT_TRUE(background.end("company", made->id).has_value());
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return kept.kept.empty(); }, 5s));
    EXPECT_TRUE(core.there.empty());
}

TEST(SealMeasures, OnePhoneAndSeveral) {
    EXPECT_EQ(seal::bits_per_second("1.5 Mbps"), 1.5e6);
    EXPECT_FALSE(seal::bits_per_second("fast").has_value());
    const auto phone = seal::measured(json::parse(R"({
        "dnPerfInfos": [{"dnPerf": [{"perfData":
                            {"avgTrafficRate": "10 Kbps", "maxTrafficRate": "50 Kbps"}}]},
                        {"dnPerf": [{"perfData":
                            {"avgTrafficRate": "5 Kbps", "maxTrafficRate": "20 Kbps"}}]}],
        "ueCommInfos": [{"commDur": 60, "trafChar": {"ulVol": 100, "dlVol": 900}}]})"));
    EXPECT_EQ(phone,
              json({{"avgDataRate", "15000 bps"},
                    {"maxDataRate", "50000 bps"},
                    {"avrDlTrafficVol", 900},
                    {"avrUlTrafficVol", 100}}));
    EXPECT_EQ(seal::together({phone, {{"avgDataRate", "5 Kbps"}, {"maxDataRate", "90 Kbps"}}}),
              json({{"avgDataRate", "10000 bps"},
                    {"maxDataRate", "90000 bps"},
                    {"avrDlTrafficVol", 900},
                    {"avrUlTrafficVol", 100}}));
    seal::Measures measures(60s);
    const auto now = seal::Clock::now();
    measures.note(kAnn, phone, now);
    EXPECT_EQ(measures.of(kAnn, now + 299s), phone);
    EXPECT_TRUE(measures.of(kAnn, now + 301s).empty()) << "too old";
    EXPECT_TRUE(measures.of(kBus, now).empty());
}

// Plays `rates`, one each minute, and returns which of them were reported.
std::vector<int> reported(const json& reporting, const std::vector<int>& rates) {
    const json content{{"reportReqs", reporting}};
    const auto start = seal::Clock::now();
    json notes;
    std::vector<int> out;
    for (std::size_t i = 0; i < rates.size(); ++i) {
        const auto what = seal::due(
            content, notes, {{"avgDataRate", std::to_string(rates[i]) + " bps"}}, start + i * 60s);
        if (what.report) {
            out.push_back(rates[i]);
        }
        if (what.last) {
            break;
        }
        notes = what.notes;
    }
    return out;
}

TEST(SealMeasures, WhenItIsReported) {
    using Rates = std::vector<int>;
    json periodic{{"reportingMode", "PERIODIC"}, {"reportingPeriod", 120}};
    EXPECT_EQ(reported(periodic, {1, 2, 3, 4, 5}), (Rates{3, 5}));
    periodic["repTerminMode"] = "EVENT_TRIGGERED_NUM_REPORTS_REACHED";
    periodic["maxNumRep"] = 1;
    EXPECT_EQ(reported(periodic, {1, 2, 3, 4, 5}), (Rates{3}));
    periodic["repTerminMode"] = "EVENT_TRIGGERED_MEAS_THR_REACHED";
    periodic["termThr"] = {{"avgDataRate", "4 bps"}};
    EXPECT_EQ(reported(periodic, {1, 2, 3, 4, 5}), (Rates{3, 4})) << "the value that ends it";

    const auto crossing = [](const char* direction) {
        return json{
            {"reportingMode", "ON_EVENT_DETECTION"},
            {"reportingThrs",
             {{{"measThrValues", {{"avgDataRate", "10 bps"}}}, {"thrDirection", direction}}}}};
    };
    const Rates rates{5, 12, 13, 9, 8, 10};
    EXPECT_EQ(reported(crossing("ASCENDING"), rates), (Rates{12, 10}));
    EXPECT_EQ(reported(crossing("DESCENDING"), rates), (Rates{5, 9}));
    EXPECT_EQ(reported(crossing("CROSSED"), rates), (Rates{12, 9, 10}));
}

TEST(SealMeasures, WhatCanBeAsked) {
    struct None : seal::MeasureOrders {
        tl::expected<std::string, seal::Refusal> order(const std::string& /*gpsi*/) override {
            return "";
        }
        bool cancel(const std::string& /*uri*/) override { return true; }
        json ask(const std::string& /*gpsi*/) override { return json::object(); }
    } none;
    const seal::Watching kind(60s, none);
    const json good{{"valUeIds", {user("ann")}}, {"notifUri", "https://company/news"}};
    const auto status = [&](const json& more) {
        auto content = good;
        content.merge_patch(more);
        const auto wrong = kind.check(content);
        return wrong.has_value() ? wrong->status : 200;
    };
    EXPECT_EQ(status(json::object()), 200);
    EXPECT_EQ(status({{"valGroupId", "g1"}}), 400);
    EXPECT_EQ(status({{"notifUri", nullptr}}), 400);
    EXPECT_EQ(status({{"measReqs", {{"measDataTypes", {"AVG_PLR"}}}}}), 403);
    EXPECT_EQ(status({{"reportReqs", {{"reportingMode", "PERIODIC"}}}}), 400);
    EXPECT_EQ(status({{"reportReqs", {{"reportingMode", "ONE_TIME"}}}}), 400);
    EXPECT_EQ(
        status(
            {{"reportReqs",
              {{"reportingMode", "ON_EVENT_DETECTION"},
               {"reportingThrs",
                {{{"measThrValues", {{"avgDataRate", "much"}}}, {"thrDirection", "CROSSED"}}}}}}}),
        400);
    auto often = good;
    often["reportReqs"] = {{"reportingMode", "PERIODIC"}, {"reportingPeriod", 1}};
    ASSERT_FALSE(kind.check(often).has_value());
    EXPECT_EQ(often.at("reportReqs").at("reportingPeriod"), 60) << "as often as it is measured";
}

// The TSCTSF, the PCF, the UDR and the NWDAF, as far as the NEF asks them here.
class Policies {
public:
    Policies() : server_(ioc_, "127.0.0.1", 0, nf_test::tls_of("hello-nf")) {
        // TS 29.565 5.3.2.2.2 and 5.3.2.4.
        on("POST", kSessions, [this](const Request& req) { return keep(req, 201, req.body); });
        on("POST", kSessions + "/{id}/delete", [this](const Request& req) {
            return drop(req.path.substr(0, req.path.rfind('/')));
        });
        // TS 29.554 5.2.
        on("POST", kBdt, [this](const Request& req) {
            auto policy = json{{"bdtReqData", json::parse(req.body)}};
            policy["bdtPolData"] = {
                {"bdtRefId", "ref-1"},
                {"transfPolicies",
                 {{{"transPolicyId", 1}, {"ratingGroup", 61}, {"recTimeInt", night("01", "03")}},
                  {{"transPolicyId", 2}, {"ratingGroup", 62}, {"recTimeInt", night("03", "05")}}}}};
            return keep(req, 201, policy.dump());
        });
        on("PATCH", kBdt + "/{id}", [this](const Request& req) { return keep(req, 200, "{}"); });
        on("DELETE", kBdt + "/{id}", [this](const Request& req) { return drop(req.path); });
        const std::string applied = "/nudr-dr/v2/application-data/bdtPolicyData/{id}";
        on("PUT", applied, [this](const Request& req) { return keep(req, 201, req.body); });
        on("DELETE", applied, [this](const Request& req) { return drop(req.path); });
        // The NWDAF, TS 29.520 5.1.
        const std::string analytics = "/nnwdaf-eventssubscription/v1/subscriptions";
        on("POST", analytics, [this](const Request& req) { return keep(req, 201, req.body); });
        on("DELETE", analytics + "/{id}", [this](const Request& req) { return drop(req.path); });
        server_.start();
        thread_ = std::jthread([this] { ioc_.run(); });
    }
    ~Policies() {
        guard_.reset();
        ioc_.stop();
    }
    Policies(const Policies&) = delete;
    Policies& operator=(const Policies&) = delete;
    static json night(const std::string& from, const std::string& to) {
        return {{"startTime", "2099-01-02T" + from + ":00:00Z"},
                {"stopTime", "2099-01-02T" + to + ":00:00Z"}};
    }
    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    // The bodies that are there now, of the paths with this in them.
    std::vector<json> now(const std::string& part) {
        const std::lock_guard lock(mutex_);
        std::vector<json> out;
        for (const auto& [path, body] : there_) {
            if (path.find(part) != std::string::npos) {
                out.push_back(body);
            }
        }
        return out;
    }

private:
    using Request = http2::Request;
    using Response = http2::Response;
    const std::string kSessions = "/ntsctsf-qos-tscai/v1/tsc-app-sessions";
    const std::string kBdt = "/npcf-bdtpolicycontrol/v1/bdtpolicies";
    void on(const char* method, const std::string& path, http2::Handler handler) {
        server_.add_route(method, path, std::move(handler));
    }
    Response keep(const Request& req, int status, const std::string& answer) {
        const std::lock_guard lock(mutex_);
        const auto path =
            req.method == "POST" ? req.path + "/" + std::to_string(++last_) : req.path;
        there_[path] = json::parse(req.body);
        auto resp = Response::json(status, answer);
        resp.headers.emplace("location", path);
        return resp;
    }
    Response drop(const std::string& path) {
        const std::lock_guard lock(mutex_);
        Response resp;
        resp.status = there_.erase(path) > 0 ? 204 : 404;
        return resp;
    }

    std::mutex mutex_;
    int last_ = 0;
    std::map<std::string, json> there_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::jthread thread_;
};

// A bus company with the real nrf, nef and seal: video for a group, and maps for it at night.
TEST(Seal, AGroupGetsItsQualityAndItsNight) {
    const auto url = clean_valkey();
    if (url.empty()) {
        GTEST_SKIP() << "no Valkey";
    }
    nf_test::Peers peers;
    Policies core;
    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/nef.json");
    auto nef_config = json::parse(in);
    nef_config["udm_base_url"] = peers.base();
    for (const char* name : {"pcf_base_url", "udr_base_url", "tsctsf_base_url", "nwdaf_base_url"}) {
        nef_config[name] = core.base();
    }
    nef_config["background_data_at_pcf"] = true;
    const auto nef_file = std::string(::testing::TempDir()) + "seal-quality-nef.json";
    std::ofstream(nef_file) << nef_config.dump();
    const auto services = services_with_phones(nf_test::kTestAfInstanceId, "city");
    settings_of_seal(
        url,
        services,
        json::array(),
        {{"qualities",
          json::array({{{"name", "video"}, {"qos_reference", "v2x-high"}, {"sst", 1}}})},
         {"background_costs",
          json::array(
              {{{"rating_group", 61}, {"cost", 9}}, {{"rating_group", 62}, {"cost", 3}}})}});
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    ::setenv("NEF_CONFIG_FILE", nef_file.c_str(), 1);
    nf_test::SpawnedProcess nef(NEF_PATH);
    ::unsetenv("NEF_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7790));
    std::optional<nf_test::SpawnedProcess> seal(std::in_place, SEAL_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_TRUE(nf_test::wait_registered("AF", "ss-nra"));

    Asker ask;
    const auto token = token_of(nf_test::kTestAfInstanceId);
    const auto line = ask(
        token, "POST", "/ss-gm/v1/group-documents", group("line-8", {{"members", {user("ann")}}}));
    ASSERT_EQ(line.status, 201) << line.body;
    const auto line_at = line.headers.find("location")->second;
    const auto where = [](const auto& resp) { return resp.headers.find("location")->second; };

    const auto video = ask(
        token,
        "POST",
        "/ss-nra/v1/unicast-subscriptions",
        {{"valGroupId", "line-8"}, {"uniQosReq", "video"}, {"notifUri", peers.base() + "/near"}});
    ASSERT_EQ(video.status, 201) << video.body;
    ASSERT_EQ(core.now("tsc-app-sessions").size(), 1U);
    const auto session = core.now("tsc-app-sessions")[0];
    EXPECT_EQ(session.at("ueId"), kAnn);
    EXPECT_EQ(session.at("qosReference"), "v2x-high");
    EXPECT_EQ(session.at("snssai"), json({{"sst", 1}}));

    const auto maps = ask(token,
                          "POST",
                          "/ss-nra/v1/bdt-policy-configs",
                          {{"valServId", "buses"},
                           {"valGroupId", "line-8"},
                           {"dataVolUe", {{"downlinkVolume", 500000000}}},
                           {"desiredTimeWindow", Policies::night("00", "06")},
                           {"desiredGeoArea", json::object()},
                           {"notifUri", peers.base() + "/near"}});
    ASSERT_EQ(maps.status, 201) << maps.body;
    EXPECT_EQ(json::parse(maps.body).at("grantTimeWindow"), Policies::night("03", "05"))
        << "the cheapest one";
    EXPECT_EQ(core.now("bdtPolicyData"),
              (std::vector<json>{{{"supi", kAnn}, {"bdtRefId", "ref-1"}}}))
        << "this UDM has the same name for both";

    // The bus joins the line, and the server restarts.
    const auto joined = ask(token,
                            "PATCH",
                            line_at,
                            {{"members", {user("ann"), {{"valUeId", "bus-2"}}}}},
                            "application/merge-patch+json");
    EXPECT_EQ(joined.status, 200) << joined.body;
    const auto there = [&](const std::string& what, std::size_t count) {
        return nf_test::wait_until_ready([&] { return core.now(what).size() == count; }, 15s);
    };
    EXPECT_TRUE(there("tsc-app-sessions", 2));
    EXPECT_TRUE(there("bdtPolicyData", 2));
    // The company watches the data rates of the line.
    const json watching{
        {"valGroupId", "line-8"},
        {"measReqs", {{"measDataTypes", {"AVG_DATA_RATE", "DL_DELAY"}}}},
        {"reportReqs",
         {{"reportingMode", "ON_EVENT_DETECTION"},
          {"reportingThrs",
           {{{"measThrValues", {{"avgDataRate", "1 Mbps"}}}, {"thrDirection", "DESCENDING"}}}}}},
        {"notifUri", peers.base() + "/near"}};
    const auto watched = ask(token, "POST", "/ss-nrm/v1/subscriptions", watching);
    ASSERT_EQ(watched.status, 201) << watched.body;
    const auto at_nwdaf = core.now("nnwdaf-eventssubscription");
    ASSERT_EQ(at_nwdaf.size(), 2U) << "one for each phone";
    http2::Client nwdaf(nf_test::tls_of("nwdaf"));
    for (const auto& one : at_nwdaf) {
        EXPECT_EQ(one.at("eventSubscriptions").size(), 2U);
        http2::ClientRequest req;
        req.method = "POST";
        req.url = one.at("notificationURI").get<std::string>();
        req.headers.emplace("content-type", "application/json");
        auto news = json::parse(R"([{"subscriptionId": "1", "eventNotifications": [
            {"event": "DN_PERFORMANCE", "dnPerfInfos":
                [{"dnPerf": [{"perfData": {"avgTrafficRate": "400000 bps"}}]}]}]}])");
        news[0]["notifCorrId"] = one.at("notifCorrId");
        req.body = news.dump();
        const auto taken = nwdaf.send(req);
        EXPECT_TRUE(taken.has_value() && taken->status == 204)
            << (taken ? taken->body : taken.error());
    }
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !peers.told("/near").empty(); }, 10s));
    const auto slow = peers.told("/near")[0];
    EXPECT_EQ(slow.at("valGroupId"), "line-8");
    EXPECT_EQ(slow.at("measData").at("avgDataRate"), "400000 bps");
    EXPECT_EQ(slow.at("failureRep")[0].at("measDataType"), "DL_DELAY");
    auto now = watching;
    now["reportReqs"] = {{"reportingMode", "ONE_TIME"}, {"immRep", true}};
    now.erase("notifUri");
    const auto at_once = ask(token, "POST", "/ss-nrm/v1/subscriptions", now);
    ASSERT_EQ(at_once.status, 200) << at_once.body;
    EXPECT_EQ(json::parse(at_once.body).at("measData"), slow.at("measData"));
    EXPECT_EQ(ask(token, "DELETE", where(watched)).status, 204);
    EXPECT_TRUE(there("nnwdaf-eventssubscription", 0));

    const auto sooner = Policies::night("01", "03").at("stopTime");
    const auto shorter =
        ask(token, "PATCH", where(video), {{"duration", sooner}}, "application/json");
    EXPECT_EQ(shorter.status, 200) << shorter.body;
    EXPECT_EQ(ask(token, "PATCH", where(maps), {{"expTime", 60}}, "application/json").status, 415);
    EXPECT_EQ(core.now("tsc-app-sessions").size(), 2U) << "it stays as it is at the core";
    seal.reset();
    seal.emplace(SEAL_PATH);
    ::unsetenv("SEAL_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_EQ(ask(token, "GET", where(video)).status, 200);
    EXPECT_EQ(ask(token, "DELETE", where(video)).status, 204);
    EXPECT_EQ(ask(token, "GET", where(video)).status, 404);
    EXPECT_TRUE(there("tsc-app-sessions", 0));
    EXPECT_EQ(ask(token, "DELETE", where(maps)).status, 204);
    EXPECT_TRUE(there("bdtPolicyData", 0));
    EXPECT_TRUE(there("bdtpolicies", 0));
}

} // namespace
