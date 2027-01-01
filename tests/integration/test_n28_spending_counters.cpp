// ADR-0833, TS 23.503 4.3.3.3 and TS 29.594: what a subscriber spends changes the status of their
// policy counter, the CHF tells the PCF, and the PCF changes the session at the SMF. Real nrf, chf
// and pcf; the UDR, the BSS and the SMF's notification endpoint are scripted here.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

const std::string kCharging = "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata";
const std::string kSubscriptions =
    "https://127.0.0.1:7784/nchf-spendinglimitcontrol/v1/subscriptions";
const std::string kSmPolicies = "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies";
constexpr std::uint16_t kPeersPort = 19996;
const std::string kPeers = "https://127.0.0.1:" + std::to_string(kPeersPort);
const std::string kUdrInstanceId = "6c9e5f3a-1d2b-4c8e-9a10-000000000833";
const std::string kCounter = "quota-exhausted"; // config/pcf.json has an action for "terminate"

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// Every charging request costs 1, every subscriber has spending limits on, and what reaches the
// SMF or the test's own subscription is kept by path.
class Peers {
public:
    explicit Peers(const std::string& counter = kCounter)
        : server_(ioc_, "127.0.0.1", kPeersPort, test_tls()) {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        const json price{
            {"id", "price-10"},
            {"name", "Data"},
            {"price", {{"value", 1.0}, {"unit", "USD"}}},
            {"unitOfMeasure", {{"amount", 1.0}, {"units", "MB"}}},
            {"prodSpecCharValueUse",
             json::array({{{"name", "ratingGroup"},
                           {"productSpecCharacteristicValue", json::array({{{"value", 10}}})}}})}};
        const json offering{{"id", "offering-10"},
                            {"name", "Data"},
                            {"isSellable", true},
                            {"lifecycleStatus", "Active"},
                            {"productOfferingPrice", json::array({{{"id", "price-10"}}})}};
        const json policy_data{
            {"smPolicySnssaiData",
             {{"1-000001",
               {{"snssai", {{"sst", 1}, {"sd", "000001"}}},
                {"smPolicyDnnData",
                 {{"internet",
                   {{"dnn", "internet"},
                    {"subscSpendingLimits", true},
                    {"spendLimInfo",
                     {{counter,
                       {{"policyCounterId", counter}, {"currentStatus", "active"}}}}}}}}}}}}}};
        const auto answer = [](int status, const json& body) {
            return [status, body](const http2::Request&) {
                return http2::Response::json(status, body.dump());
            };
        };
        server_.add_route(
            "GET", catalog + "/productOffering", answer(200, json::array({offering})));
        server_.add_route(
            "GET", catalog + "/productOfferingPrice", answer(200, json::array({price})));
        server_.add_route("GET", catalog + "/productOfferingPrice/{id}", answer(200, price));
        server_.add_route("GET", prepay + "/bucket", answer(200, json::array()));
        for (const char* action : {"/reserveBalance", "/adjustBalance"}) {
            server_.add_route("POST", prepay + action, [](const http2::Request& req) {
                auto body = json::parse(req.body);
                body["id"] = "action-1";
                body["status"] = "completed";
                return http2::Response::json(201, body.dump());
            });
        }
        server_.add_route(
            "GET", "/nudr-dr/v2/policy-data/ues/{ueId}/sm-data", answer(200, policy_data));
        for (const std::string path : {"/smf/update", "/own/notify", "/own/terminate"}) {
            server_.add_route("POST", path, [this, path](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                received_[path].push_back(json::parse(req.body));
                http2::Response resp;
                resp.status = 204;
                return resp;
            });
        }
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Peers() {
        ioc_.stop();
        thread_.join();
    }
    Peers(const Peers&) = delete;
    Peers& operator=(const Peers&) = delete;

    std::vector<json> received(const std::string& path) {
        const std::lock_guard lock(mutex_);
        return received_[path];
    }
    bool wait_for(const std::string& path, std::size_t count) {
        return nf_test::wait_until_ready([&] { return received(path).size() >= count; },
                                         std::chrono::seconds(10));
    }

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::map<std::string, std::vector<json>> received_;
};

// config/chf.json with one counter: "near-limit" from 2, "terminate" from 3.
std::filesystem::path chf_config() {
    json config = json::parse(std::ifstream(CONFIG_DIR "/chf.json"));
    config["policy_counters"] =
        json::array({{{"policyCounterId", kCounter},
                      {"baseStatus", "active"},
                      {"period", "none"},
                      {"limits",
                       json::array({{{"spend", 2}, {"status", "near-limit"}},
                                    {{"spend", 3}, {"status", "terminate"}}})}}});
    const auto path = std::filesystem::temp_directory_path() /
                      ("chf-counters-" + std::to_string(::getpid()) + ".json");
    std::ofstream(path) << config.dump();
    return path;
}

class Session {
public:
    Session() : client_(test_tls()) { nf_test::attach_test_tokens(client_); }

    std::optional<http2::Response>
    send(const std::string& method, const std::string& url, const json& body = {}) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (url.find("/chf-admin/") != std::string::npos) {
            const auto token = admin_tokens_.get_bearer_token();
            req.headers.emplace("authorization", "Bearer " + token.value_or(""));
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        if (!resp) {
            return std::nullopt;
        }
        http2::Response out;
        out.status = resp->status;
        out.body = resp->body;
        if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
            out.headers.emplace("location", it->second);
        }
        return out;
    }

    json sm_policy(const std::string& supi, std::string* id = nullptr) {
        const auto resp = send("POST",
                               kSmPolicies,
                               {{"supi", supi},
                                {"pduSessionId", 1},
                                {"pduSessionType", "IPV4"},
                                {"dnn", "internet"},
                                {"notificationUri", kPeers + "/smf"},
                                {"sliceInfo", {{"sst", 1}, {"sd", "000001"}}}});
        if (!resp || resp->status != 201) {
            ADD_FAILURE() << (resp ? resp->body : "no answer");
            return json::object();
        }
        if (id != nullptr) {
            const auto& location = resp->headers.find("location")->second;
            *id = location.substr(location.rfind('/') + 1);
        }
        return json::parse(resp->body);
    }

    std::string charge(const std::string& url,
                       const std::string& supi,
                       int sequence,
                       std::optional<int> used = std::nullopt) {
        json usage{{"ratingGroup", 10}};
        if (used) {
            usage["usedUnitContainer"] =
                json::array({{{"localSequenceNumber", sequence}, {"totalVolume", *used}}});
        }
        const auto resp = send(
            "POST",
            url,
            {{"nfConsumerIdentification", {{"nodeFunctionality", "SMF"}}},
             {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
             {"invocationSequenceNumber", sequence},
             {"subscriberIdentifier", supi},
             {"multipleUnitUsage", json::array({usage})}});
        if (!resp || resp->status / 100 != 2) {
            ADD_FAILURE() << (resp ? resp->body : "no answer");
            return {};
        }
        const auto it = resp->headers.find("location");
        return it == resp->headers.end() ? "" : it->second.substr(it->second.rfind('/') + 1);
    }

    // The status the CHF gives a new subscription of this subscriber.
    std::string status(const std::string& supi) {
        const auto resp = send("POST",
                               kSubscriptions,
                               {{"supi", supi},
                                {"policyCounterIds", json::array({kCounter})},
                                {"notifUri", kPeers + "/own"},
                                {"notifId", "own-1"}});
        if (!resp || resp->status != 201) {
            ADD_FAILURE() << (resp ? resp->body : "no answer");
            return {};
        }
        return json::parse(resp->body).at("statusInfos").at(kCounter).at("currentStatus");
    }

private:
    http2::Client client_;
    sbi_core::OAuth2Client admin_tokens_{nf_test::test_af_client(),
                                         std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                         nf_test::kTestAfInstanceId,
                                         "chf-admin",
                                         "CHF"};
};

// Real nrf, chf and pcf; the CHF runs with `config`, which is deleted once it has started.
class Lab {
public:
    explicit Lab(std::filesystem::path config) : config_(std::move(config)) {
        nrf_.emplace(NRF_PATH);
        ::setenv("CHF_CONFIG_FILE", config_.c_str(), 1);
        ::setenv("CHF_PRODUCT_CATALOG_BASE", kPeers.c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", kPeers.c_str(), 1);
        ::setenv("PCF_UDR_BASE_URL", kPeers.c_str(), 1);
        chf_.emplace(CHF_PATH);
        pcf_.emplace(PCF_PATH);
        for (const char* name : {"CHF_CONFIG_FILE",
                                 "CHF_PRODUCT_CATALOG_BASE",
                                 "CHF_BALANCE_MANAGEMENT_BASE",
                                 "PCF_UDR_BASE_URL"}) {
            ::unsetenv(name);
        }
    }

    void wait_ready(Session& session) {
        for (const auto& url : {kCharging, kSmPolicies}) {
            ASSERT_TRUE(nf_test::wait_until_ready(
                [&] { return session.send("POST", url, json::object()).has_value(); },
                std::chrono::seconds(20)))
                << url << " never became reachable";
        }
        std::filesystem::remove(config_);

        // The NRF gives the PCF a token for the UDR only when a UDR is registered.
        const json udr{
            {"nfInstanceId", kUdrInstanceId},
            {"nfType", "UDR"},
            {"nfStatus", "REGISTERED"},
            {"ipv4Addresses", json::array({"127.0.0.1"})},
            {"nfServices",
             json::array(
                 {{{"serviceInstanceId", "nudr-dr"},
                   {"serviceName", "nudr-dr"},
                   {"versions",
                    json::array({{{"apiVersionInUri", "v2"}, {"apiFullVersion", "2.0.0"}}})},
                   {"scheme", "https"},
                   {"nfServiceStatus", "REGISTERED"}}})}};
        const auto registered = session.send(
            "PUT", "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/" + kUdrInstanceId, udr);
        ASSERT_TRUE(registered.has_value());
        ASSERT_EQ(registered->status, 201) << registered->body;
    }

private:
    std::filesystem::path config_;
    std::optional<nf_test::SpawnedProcess> nrf_, chf_, pcf_;
};

json ambr(const json& decision) {
    return decision.at("sessRules").begin().value().at("authSessAmbr");
}

} // namespace

TEST(N28SpendingCounters, SpendingChangesTheStatusThePolicyAndTheSession) {
    Peers peers;
    Lab lab(chf_config());
    Session session;
    ASSERT_NO_FATAL_FAILURE(lab.wait_ready(session));

    const auto run = std::to_string(::getpid());
    const std::string spender = "imsi-99970" + std::string(10 - run.size(), '0') + run;
    const std::string other = "imsi-99971" + std::string(10 - run.size(), '0') + run;

    std::string first_policy;
    const auto before = session.sm_policy(spender, &first_policy);
    ASSERT_TRUE(before.contains("sessRules"));
    EXPECT_NE(ambr(before).at("downlink"), "1 Kbps");
    EXPECT_EQ(session.status(spender), "active");

    // Spending 1, 2 and 3. The first limit has no action at the PCF; the second one has.
    const auto ref = session.charge(kCharging, spender, 1);
    const auto charging = kCharging + "/" + ref;
    session.charge(charging + "/update", spender, 2);
    ASSERT_TRUE(peers.wait_for("/own/notify", 1));
    const auto near = peers.received("/own/notify").at(0);
    EXPECT_EQ(near.at("supi"), spender);
    EXPECT_EQ(near.at("notifId"), "own-1");
    EXPECT_EQ(near.at("statusInfos").at(kCounter).at("currentStatus"), "near-limit");
    EXPECT_TRUE(peers.received("/smf/update").empty());

    session.charge(charging + "/update", spender, 3);
    ASSERT_TRUE(peers.wait_for("/smf/update", 1)) << "the SMF was not told";
    EXPECT_EQ(ambr(peers.received("/smf/update").at(0).at("smPolicyDecision")).at("downlink"),
              "1 Kbps");

    // The status already applies to this subscriber's next session, and to nobody else's.
    const auto next = session.sm_policy(spender);
    EXPECT_EQ(ambr(next).at("downlink"), "1 Kbps");
    EXPECT_EQ(next.at("sessRules").size(), 1U);
    EXPECT_EQ(next.at("sessRules").begin().value().at("authDefQos"),
              before.at("sessRules").begin().value().at("authDefQos"));
    EXPECT_EQ(ambr(session.sm_policy(other)), ambr(before));

    // A counter that follows spending cannot be set by hand.
    const auto by_hand =
        session.send("PUT",
                     "https://127.0.0.1:7784/chf-admin/v1/policy-counters/" + kCounter,
                     {{"currentStatus", "active"}});
    ASSERT_TRUE(by_hand.has_value());
    EXPECT_EQ(by_hand->status, 403);

    // Nothing of the three reservations was used, so releasing the session gives all of it back.
    // The sessions get their speed back.
    session.charge(charging + "/release", spender, 4);
    ASSERT_TRUE(peers.wait_for("/smf/update", 3)); // both sessions of this subscriber
    for (const std::size_t i : {1U, 2U}) {
        EXPECT_EQ(ambr(peers.received("/smf/update").at(i).at("smPolicyDecision")), ambr(before));
    }
    EXPECT_EQ(session.status(spender), "active");

    // The subscriber is removed: every subscription ends, the PCF's included.
    const auto removed =
        session.send("DELETE", "https://127.0.0.1:7784/chf-admin/v1/subscribers/" + spender);
    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ(removed->status, 204);
    ASSERT_TRUE(peers.wait_for("/own/terminate", 2)); // this test subscribed twice
    const json expected{
        {"supi", spender}, {"notifId", "own-1"}, {"termCause", "REMOVED_SUBSCRIBER"}};
    EXPECT_EQ(peers.received("/own/terminate").at(0), expected);
    const auto again =
        session.send("POST",
                     kSmPolicies + "/" + first_policy + "/spending-limit-notify/terminate",
                     {{"supi", spender}});
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->status, 404) << "the PCF did not process the CHF's termination";
}

// ADR-0855: the counter and the actions as shipped, with a tenth of the shipped amounts.
TEST(N28SpendingCounters, AThrottledBundleStepsDownThroughTheShippedSpeedLevels) {
    json config = json::parse(std::ifstream(CONFIG_DIR "/chf.json"));
    ASSERT_EQ(config.at("policy_counters").size(), 1U);
    auto& counter = config["policy_counters"][0];
    ASSERT_EQ(counter.at("limits").size(), 3U);
    for (auto& limit : counter["limits"]) {
        limit["spend"] = limit["spend"].get<double>() / 10.0;
    }
    const auto path = std::filesystem::temp_directory_path() /
                      ("chf-speed-" + std::to_string(::getpid()) + ".json");
    std::ofstream(path) << config.dump();

    Peers peers(counter.at("policyCounterId"));
    Lab lab(path);
    Session session;
    ASSERT_NO_FATAL_FAILURE(lab.wait_ready(session));

    const auto run = std::to_string(::getpid());
    const std::string supi = "imsi-99974" + std::string(10 - run.size(), '0') + run;
    const auto full_speed = ambr(session.sm_policy(supi));
    // ADR-1067: two sessions that hold 1.0 each and have used nothing. The first limit is 1.0.
    const auto idle = session.charge(kCharging, supi, 1);
    const auto ref = session.charge(kCharging, supi, 1);
    session.charge(kCharging + "/" + ref + "/update", supi, 2, 0); // still nothing
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_TRUE(peers.received("/smf/update").empty()) << "slowed down by money that waits";
    const std::vector<std::string> speeds{"100 Mbps", "10 Mbps", "1 Mbps"};
    for (std::size_t step = 0; step < speeds.size(); ++step) {
        // 0.1, 1.1 and 2.1 used, and the grant in use.
        session.charge(kCharging + "/" + ref + "/update",
                       supi,
                       static_cast<int>(step) + 3,
                       100'000 + 1'000'000 * static_cast<int>(step));
        ASSERT_TRUE(peers.wait_for("/smf/update", step + 1)) << speeds[step];
        const auto now = ambr(peers.received("/smf/update").at(step).at("smPolicyDecision"));
        EXPECT_EQ(now.at("downlink"), speeds[step]);
        EXPECT_EQ(now.at("uplink"), speeds[step]);
        EXPECT_NE(now, full_speed);
    }
    EXPECT_EQ(ambr(session.sm_policy(supi)).at("downlink"), "1 Mbps");

    // The idle one takes nothing off when it ends; the other one ends at what it used, 2.1.
    session.charge(kCharging + "/" + idle + "/release", supi, 2, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(peers.received("/smf/update").size(), 3U);
    session.charge(kCharging + "/" + ref + "/release", supi, 6, 2'100'000);
    ASSERT_TRUE(peers.wait_for("/smf/update", 4));
    EXPECT_EQ(ambr(session.sm_policy(supi)).at("downlink"), "10 Mbps");
    // A session that is never used and ends leaves the counter where it was.
    const auto unused = session.charge(kCharging, supi, 1);
    session.charge(kCharging + "/" + unused + "/release", supi, 2);
    EXPECT_EQ(ambr(session.sm_policy(supi)).at("downlink"), "10 Mbps");
}

// ADR-0950, found in the v0.4.0 pilot: the SMF asks again when 80 % of a grant is used, and the
// rest of it was counted as spent all the same, more with every report. A customer was at the limit
// of 1 GB with 0.72 GB used.
TEST(N28SpendingCounters, WhatIsLeftOfAGrantIsNotSpent) {
    // Totals of the session (the shipped mode), or what came since the last report.
    for (const bool intervals : {false, true}) {
        const auto path = chf_config();
        if (intervals) {
            auto config = json::parse(std::ifstream(path));
            config["usage_settlement_mode"] = "sum_of_intervals";
            std::ofstream(path) << config.dump();
        }
        Peers peers(kCounter);
        Lab lab(path);
        Session session;
        ASSERT_NO_FATAL_FAILURE(lab.wait_ready(session));
        const auto run = std::to_string(::getpid());
        const std::string supi =
            (intervals ? "imsi-99975" : "imsi-99976") + std::string(10 - run.size(), '0') + run;
        const auto base = session.status(supi);

        // Every grant is 1,000,000 octets for 1.0; the limits are 2.0 and 3.0.
        const auto ref = session.charge(kCharging, supi, 1);
        const auto update = kCharging + "/" + ref + "/update";
        session.charge(update, supi, 2, 800'000); // 0.8 used + 1.0 granted
        EXPECT_EQ(session.status(supi), base) << intervals;
        session.charge(update, supi, 3, intervals ? 800'000 : 1'600'000); // 1.6 + 1.0
        EXPECT_EQ(session.status(supi), "near-limit") << intervals;
        session.charge(update, supi, 4, intervals ? 300'000 : 1'900'000); // 1.9 + 1.0
        EXPECT_EQ(session.status(supi), "near-limit") << intervals;
        session.charge(update, supi, 5, intervals ? 200'000 : 2'100'000); // 2.1 + 1.0
        EXPECT_EQ(session.status(supi), "terminate") << intervals;
        // The end: what was used, 2.1. Then a session of 0.8 more, 2.9, which is below the limit.
        session.charge(kCharging + "/" + ref + "/release", supi, 6, intervals ? 0 : 2'100'000);
        EXPECT_EQ(session.status(supi), "near-limit") << intervals;
        const auto second = session.charge(kCharging, supi, 1);
        EXPECT_EQ(session.status(supi), "terminate") << intervals; // 2.1 + 1.0
        session.charge(kCharging + "/" + second + "/release", supi, 2, 800'000);
        EXPECT_EQ(session.status(supi), "near-limit") << intervals;
    }
}
