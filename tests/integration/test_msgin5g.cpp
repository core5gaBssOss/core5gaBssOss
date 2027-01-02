// ADR-1107: messages between applications and devices, TS 23.554, TS 29.538. First the rules of
// the server and of the gateways, then the real msgin5g and msggw with the real nrf and seal.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/nf_service.hpp"

#include <boost/asio/io_context.hpp>

#include <algorithm>
#include <condition_variable>

#include "enabler_peers.hpp"
#include "exchange.hpp"
#include "gateway.hpp"
#include "seal_testing.hpp"
#include "topics.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using namespace seal_testing;
using msgin5g::Clock;

constexpr const char* kPump = "pump-7@meters.example";
constexpr const char* kPhone = "97150000001@sms.example";

json at(const std::string& type, const std::string& id) {
    return {{"addrType", type}, {"addr", id}};
}

json directory_setting(const std::string& caller, const std::string& gateway) {
    return {
        {"applications",
         {{{"as_svc_id", "water"},
           {"caller", caller},
           {"may_send_to", {"UE", "AS", "GROUP", "TOPIC", "BC"}}},
          {{"as_svc_id", "alarms"}, {"caller", caller}, {"may_send_to", {"AS"}}}}},
        {"networks",
         {{{"domain", "sms.example"}, {"kind", "L3G"}, {"base_url", gateway}, {"caller", "msggw"}},
          {{"domain", "meters.example"},
           {"kind", "N3G"},
           {"base_url", gateway},
           {"caller", "msggw"}},
          {{"domain", "abroad.example"},
           {"kind", "SERVER"},
           {"base_url", "https://abroad"},
           {"caller", "abroad"}}}},
        {"broadcast_gateway", {{"base_url", gateway}, {"caller", "msggw"}}}};
}

json message(const json& to, const std::string& id, bool keep = false, bool report = false) {
    return {{"oriAddr", at("AS", "water")},
            {"destAddr", to},
            {"msgId", id},
            {"payload", "open the valve"},
            {"delivStReqInd", report},
            {"stoAndFwInd", keep}};
}

// The others: who is away answers 503.
struct World {
    std::mutex mutex;
    std::condition_variable news;
    std::vector<std::pair<std::string, json>> got;
    std::map<std::string, int> answers; // by the start of the URL
    std::map<std::string, std::string> registered;
    std::map<std::string, std::vector<std::string>> groups;
    std::map<std::string, int> counted;
    std::shared_ptr<const msgin5g::Directory> directory =
        std::make_shared<const msgin5g::Directory>(
            *msgin5g::parse_directory(directory_setting("me", "https://gateway")));

    msgin5g::Exchange::Peers peers(msgin5g::Topics* topics = nullptr) {
        return {.post = [this](const std::string& url,
                               const json& body) -> tl::expected<int, std::string> {
                    const std::scoped_lock lock(mutex);
                    for (const auto& [start, status] : answers) {
                        if (url.starts_with(start)) {
                            return status;
                        }
                    }
                    got.emplace_back(url, body);
                    news.notify_all();
                    return 204;
                },
                .directory = [this] { return directory; },
                .registered = [this](const std::string& id)
                    -> std::optional<msgin5g::Registrations::Registered> {
                    const std::scoped_lock lock(mutex);
                    const auto it = registered.find(id);
                    return it == registered.end()
                               ? std::nullopt
                               : std::optional(msgin5g::Registrations::Registered{it->second});
                },
                .group = [this](const std::string& id)
                    -> tl::expected<std::vector<std::string>, std::string> {
                    const auto it = groups.find(id);
                    if (it == groups.end()) {
                        return tl::unexpected("there is no such group");
                    }
                    return it->second;
                },
                .subscribers =
                    [topics](const std::string& topic) {
                        return topics->subscribers(topic, Clock::now());
                    },
                .count =
                    [this](const std::string& kind, const std::string& result) {
                        const std::scoped_lock lock(mutex);
                        ++counted[kind + " " + result];
                    }};
    }
    bool has(std::size_t count, std::chrono::milliseconds within = 5s) {
        std::unique_lock lock(mutex);
        return news.wait_for(lock, within, [&] { return got.size() >= count; });
    }
    void answer(const std::string& start, int status) {
        const std::scoped_lock lock(mutex);
        answers[start] = status;
    }
};

msgin5g::Exchange::Settings quick() {
    return {.most = 10, .most_recipients = 5, .retry = 1s, .longest = 60s, .workers = 2};
}

TEST(Messages, EachGoesToWhoKnowsTheRecipient) {
    World world;
    Memory memory;
    world.registered["alarms"] = "https://alarms/in";
    msgin5g::Exchange exchange(memory, quick(), world.peers());
    int id = 0;
    const auto take = [&](const json& to) {
        const auto answer = exchange.take(message(to, "m" + std::to_string(++id)), false);
        return answer.value("status", "");
    };
    EXPECT_EQ(take(at("UE", kPhone)), "");
    EXPECT_EQ(take(at("UE", kPump)), "");
    EXPECT_EQ(take(at("UE", "x@abroad.example")), "");
    EXPECT_EQ(take(at("AS", "alarms")), "");
    EXPECT_EQ(take(at("BC", "harbour")), "");
    EXPECT_EQ(take(at("UE", "x@nowhere.example")), "DELY_FAILED");
    EXPECT_EQ(take(at("AS", "nobody")), "DELY_FAILED");
    ASSERT_EQ(world.got.size(), 5U);
    EXPECT_EQ(world.got[0].first, "https://gateway/msgg-l3gdelivery/v1/deliver-message");
    EXPECT_EQ(world.got[1].first, "https://gateway/msgg-n3gdelivery/v1/deliver-message");
    EXPECT_EQ(world.got[2].first, "https://abroad/msgs-msgdelivery/v1/deliver-ue-message");
    EXPECT_EQ(world.got[3].first, "https://alarms/in");
    EXPECT_EQ(world.got[4].first, "https://gateway/msgg-bgdelivery/v1/deliver-message");
    EXPECT_FALSE(world.got[0].second.contains("stoAndFwInd")) << "L3gMessageDelivery has none";
    EXPECT_TRUE(world.got[2].second.contains("stoAndFwInd")) << "UEMessageDelivery needs it";

    // What came from another server does not go on to a third one.
    EXPECT_EQ(exchange.take(message(at("UE", "y@abroad.example"), "z"), true).at("status"),
              "DELY_FAILED");
    EXPECT_EQ(world.got.size(), 5U);
}

TEST(Messages, AMessageThatComesAgainIsDeliveredOnce) {
    World world;
    Memory memory;
    msgin5g::Exchange exchange(memory, quick(), world.peers());
    world.answer("https://gateway", 503);
    EXPECT_EQ(exchange.take(message(at("UE", kPump), "m1"), false).at("status"), "DELY_FAILED");
    world.answers.clear();
    const auto first = exchange.take(message(at("UE", kPump), "m1"), false);
    EXPECT_FALSE(first.contains("status")) << "after a failure its sender may try again";
    EXPECT_EQ(exchange.take(message(at("UE", kPump), "m1"), false), first);
    EXPECT_EQ(world.got.size(), 1U);
    EXPECT_FALSE(exchange.take(message(at("UE", kPump), "m2"), false).contains("status"));
    EXPECT_EQ(world.got.size(), 2U);
}

TEST(Messages, WhatWaitsOutlivesARestartAndGoesWhenTheApplicationIsBack) {
    World world;
    Memory memory;
    {
        msgin5g::Exchange exchange(memory, quick(), world.peers());
        EXPECT_EQ(exchange.take(message(at("AS", "alarms"), "m1", false), false).at("status"),
                  "DELY_FAILED");
        EXPECT_EQ(exchange.take(message(at("AS", "alarms"), "m2", true), false).at("status"),
                  "DELY_STORED");
        EXPECT_EQ(exchange.kept(), 1U);
    }
    auto slow = quick();
    slow.retry = 60s;
    msgin5g::Exchange exchange(memory, slow, world.peers());
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(exchange.kept(), 1U);
    {
        const std::scoped_lock lock(world.mutex);
        world.registered["alarms"] = "https://alarms/in";
    }
    exchange.wake("alarms");
    ASSERT_TRUE(world.has(1));
    EXPECT_EQ(world.got[0].second.at("msgId"), "m2");
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return exchange.kept() == 0; }, 5s));
    EXPECT_TRUE(memory.kept.empty());
}

TEST(Messages, WhoeverAskedHearsThatAMessageIsGivenUp) {
    World world;
    Memory memory;
    world.registered["water"] = "https://water/in";
    world.answer("https://gateway", 503);
    msgin5g::Exchange exchange(memory, quick(), world.peers());
    auto text = message(at("UE", kPump), "m1", true, true);
    text["stoAndFwParams"] = {{"exprTime", sbi_core::format_rfc3339(Clock::now() + 2s)}};
    text["notiUrl"] = "https://water/lost";
    EXPECT_EQ(exchange.take(text, false).at("status"), "DELY_STORED");
    ASSERT_TRUE(world.has(2, 8s));
    EXPECT_EQ(world.got[0].first, "https://water/lost");
    EXPECT_EQ(world.got[0].second.at("status"), "DELY_FAILED");
    EXPECT_EQ(world.got[1].first, "https://water/in");
    EXPECT_EQ(world.got[1].second.at("delivSt"), "REPT_DELY_FAILED");
    EXPECT_EQ(world.got[1].second.at("oriAddr"), at("UE", kPump));
}

TEST(Messages, AGroupGetsOneForEachMemberButTheSender) {
    World world;
    Memory memory;
    world.groups["pumps"] = {kPump, kPhone, "water"};
    world.groups["all"] = {"1@sms.example",
                           "2@sms.example",
                           "3@sms.example",
                           "4@sms.example",
                           "5@sms.example",
                           "6@sms.example"};
    msgin5g::Exchange exchange(memory, quick(), world.peers());
    EXPECT_FALSE(exchange.take(message(at("GROUP", "pumps"), "m1"), false).contains("status"));
    ASSERT_TRUE(world.has(2));
    std::set<std::string> to;
    for (const auto& [url, body] : world.got) {
        to.insert(body.at("destAddr").at("addr"));
    }
    EXPECT_EQ(to, (std::set<std::string>{kPump, kPhone}));
    EXPECT_EQ(exchange.take(message(at("GROUP", "all"), "m2"), false).at("failureCause"),
              "too many recipients");
    EXPECT_EQ(exchange.take(message(at("GROUP", "none"), "m3"), false).at("failureCause"),
              "there is no such group");
    EXPECT_FALSE(world.has(3, 200ms));
}

TEST(Topics, WhoWantsATopicGetsItsMessagesAndOtherServersHearOfIt) {
    Memory kept;
    Memory lists_kept;
    std::mutex mutex;
    std::vector<json> told;
    ue_tracking::Mailbox lists(
        lists_kept,
        {.most = 5, .longest = 60s, .most_waiting = 20, .again = 100ms},
        [&](const std::string&, const std::string&, const json& body) {
            const std::scoped_lock lock(mutex);
            told.push_back(body);
            return true;
        },
        [](const std::string&, const json& news) { return msgin5g::Topics::notification(news); });
    msgin5g::Topics topics(kept, {.most = 2, .most_subscribers = 2, .longest = 60s}, lists);
    const auto now = Clock::now();
    const auto wish = [](const std::string& who, const json& names) {
        return json{{"oriAddr", at("UE", who)}, {"msgTopics", names}};
    };
    ASSERT_TRUE(topics.subscribe(wish(kPump, {"frost"}), now));
    ASSERT_TRUE(topics.subscribe_to_list(
        "abroad",
        {{"oriAddr", at("AS", "server")}, {"notificationURI", "https://abroad/topics"}},
        now));
    ASSERT_TRUE(topics.subscribe(wish(kPhone, {"frost", "flood"}), now));
    EXPECT_EQ(topics.subscribers("frost", now).size(), 2U);
    EXPECT_EQ(topics.subscribe(wish("3@sms.example", {"frost"}), now).error().status, 503);
    EXPECT_EQ(topics.subscribe(wish(kPump, {"heat", "wind"}), now).error().status, 503);
    ASSERT_TRUE(topics.unsubscribe(wish(kPhone, {"flood"}), now));
    EXPECT_EQ(topics.unsubscribe(wish(kPhone, {"flood"}), now).error().status, 404);
    EXPECT_TRUE(topics.subscribers("frost", now + 61s).empty());

    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::scoped_lock lock(mutex);
            std::size_t all = 0;
            for (const auto& one : told) {
                all += one.at("msgTopics").size();
            }
            return all >= 3;
        },
        5s));
    json all = json::array();
    for (const auto& one : told) {
        for (const auto& topic : one.at("msgTopics")) {
            all.push_back(topic);
        }
    }
    EXPECT_EQ(all,
              json({{{"msgTopic", "frost"}, {"updateStat", "CREATED"}},
                    {{"msgTopic", "flood"}, {"updateStat", "CREATED"}},
                    {{"msgTopic", "flood"}, {"updateStat", "DELETED"}}}));
    msgin5g::Topics again(kept, {.most = 2, .most_subscribers = 2, .longest = 60s}, lists);
    EXPECT_EQ(again.subscribers("frost", now).size(), 2U) << "after a restart";
}

TEST(Directory, NobodySpeaksForADeviceOfSomeoneElse) {
    const auto directory = *msgin5g::parse_directory(directory_setting("me", "https://gateway"));
    const msgin5g::Caller gateway{.token_sub = "1", .certificate = {"msggw", "localhost"}};
    const msgin5g::Caller me{.token_sub = "me", .certificate = {"af"}};
    EXPECT_TRUE(directory.speaks_for(gateway, at("UE", kPump)));
    EXPECT_TRUE(directory.speaks_for(gateway, at("BC", "harbour")));
    EXPECT_FALSE(directory.speaks_for(gateway, at("AS", "water")));
    EXPECT_FALSE(directory.speaks_for(gateway, at("UE", "x@abroad.example")));
    EXPECT_FALSE(directory.speaks_for(gateway, at("UE", "x")));
    EXPECT_TRUE(directory.speaks_for(me, at("AS", "water")));
    EXPECT_FALSE(directory.speaks_for(me, at("UE", kPump)));
    auto wrong = directory_setting("localhost", "http://gateway");
    EXPECT_FALSE(msgin5g::parse_directory(wrong));
}

json gateway_setting(const std::string& platform) {
    return {
        {"sms_domain", "sms.example"},
        {"application_numbers", {{{"as_svc_id", "water"}, {"number", "800100"}}}},
        {"device_platforms",
         {{{"domain", "meters.example"}, {"url", platform}, {"caller", "af"}, {"reports", false}}}},
        {"broadcast_areas",
         {{{"area_id", "harbour"},
           {"tracking_areas", {{{"mcc", "999"}, {"mnc", "70"}, {"tac", "000001"}}}},
           {"message_identifier", 4379},
           {"on_air_seconds", 60}}}}};
}

TEST(Gateway, AMessageBecomesAnSmsARequestOrABroadcast) {
    const auto settings = *msggw::parse_settings(gateway_setting("https://meters/in"));
    std::vector<std::pair<std::string, json>> asked;
    std::optional<msggw::Answer> answer = msggw::Answer{202, {{"id", "17"}}};
    const msggw::Peers peers{.server_base = "https://server",
                             .smsc_base = "https://smsc",
                             .broadcast_base = "https://cbcf",
                             .ask = [&](const std::string& url, const json& body) {
                                 asked.emplace_back(url, body);
                                 return answer;
                             }};
    EXPECT_EQ(*msggw::send_sms(settings, peers, message(at("UE", kPhone), "m1")), "17");
    EXPECT_EQ(
        asked[0].second,
        json({{"gpsi", "msisdn-97150000001"}, {"from", "800100"}, {"text", "open the valve"}}));
    auto other = message(at("UE", kPhone), "m1");
    other["oriAddr"] = at("AS", "alarms");
    EXPECT_EQ(msggw::send_sms(settings, peers, other).error().status, 403) << "it has no number";
    EXPECT_EQ(
        msggw::send_sms(settings, peers, message(at("UE", "me@sms.example"), "m")).error().status,
        404);

    ASSERT_TRUE(msggw::send_to_device(settings, peers, message(at("UE", kPump), "m2")));
    EXPECT_EQ(asked[1].first, "https://meters/in");
    EXPECT_EQ(asked[1].second.at("to"), kPump);

    const auto now = Clock::now();
    ASSERT_TRUE(msggw::send_broadcast(settings, peers, message(at("BC", "harbour"), "m3"), now));
    EXPECT_EQ(asked[2].first, "https://cbcf/cbcf/v1/warnings");
    EXPECT_EQ(asked[2].second.at("area").at("trackingAreas").at(0).at("tac"), "000001");
    EXPECT_EQ(
        msggw::send_broadcast(settings, peers, message(at("BC", "city"), "m"), now).error().status,
        404);

    // A refusal is for ever, silence is not.
    answer = msggw::Answer{422, {}};
    EXPECT_EQ(msggw::send_to_device(settings, peers, message(at("UE", kPump), "m")).error().status,
              400);
    answer = std::nullopt;
    EXPECT_EQ(msggw::send_to_device(settings, peers, message(at("UE", kPump), "m")).error().status,
              504);
}

TEST(Gateway, DevicesAndPhonesAnswerForThemselvesOnly) {
    const auto settings = *msggw::parse_settings(gateway_setting("https://meters/in"));
    std::vector<std::pair<std::string, json>> asked;
    json answer{{"msgId", "1"}};
    const msggw::Peers peers{.server_base = "https://server",
                             .smsc_base = "https://smsc",
                             .broadcast_base = "https://cbcf",
                             .ask = [&](const std::string& url, const json& body) {
                                 asked.emplace_back(url, body);
                                 return std::optional(msggw::Answer{200, answer});
                             }};
    const auto af = [](const std::string& name) { return name == "af"; };
    const auto other = [](const std::string& name) { return name == "smsc"; };
    const json level{{"from", kPump}, {"to", "water"}, {"id", "9"}, {"payload", "low"}};
    EXPECT_EQ(msggw::message_from_device(settings, peers, other, level).error().status, 403);
    ASSERT_TRUE(msggw::message_from_device(settings, peers, af, level));
    EXPECT_EQ(asked[0].first, "https://server/msgs-msgdelivery/v1/deliver-ue-message");
    EXPECT_EQ(asked[0].second.at("oriAddr"), at("UE", kPump));

    ASSERT_TRUE(msggw::sms_from_phone(
        settings, peers, {{"from", "msisdn-97150000001"}, {"number", "800100"}, {"text", "stop"}}));
    EXPECT_EQ(asked[1].second.at("oriAddr"), at("UE", kPhone));
    EXPECT_EQ(asked[1].second.at("destAddr"), at("AS", "water"));
    EXPECT_EQ(msggw::sms_from_phone(
                  settings, peers, {{"from", "msisdn-1"}, {"number", "5"}, {"text", "stop"}})
                  .error()
                  .status,
              404);

    answer["status"] = "DELY_FAILED";
    EXPECT_EQ(msggw::message_from_device(settings, peers, af, level).error().status, 404);
}

TEST(Gateway, AReportComesWhenThePhoneHasTheSmsAndOutlivesARestart) {
    Memory memory;
    std::mutex mutex;
    std::string state = "pending";
    std::vector<json> reports;
    const msggw::Peers peers{
        .server_base = "https://server",
        .smsc_base = "https://smsc",
        .broadcast_base = "https://cbcf",
        .ask = [&](const std::string& url, const json& body) -> std::optional<msggw::Answer> {
            const std::scoped_lock lock(mutex);
            if (url == "https://smsc/smsc-admin/v1/messages/17") {
                return msggw::Answer{200, {{"id", "17"}, {"state", state}}};
            }
            reports.push_back(body);
            return msggw::Answer{200, json::object()};
        }};
    {
        msggw::Reports waiting(memory, 5, 1s, 60s, peers);
        ASSERT_TRUE(waiting.expect_sms("17", message(at("UE", kPhone), "m1")));
        std::this_thread::sleep_for(200ms);
        EXPECT_TRUE(reports.empty());
    }
    EXPECT_EQ(memory.kept.size(), 1U);
    state = "delivered";
    const msggw::Reports waiting(memory, 5, 1s, 60s, peers);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::scoped_lock lock(mutex);
            return !reports.empty();
        },
        5s));
    EXPECT_EQ(reports[0],
              json({{"oriAddr", at("UE", kPhone)},
                    {"destAddr", at("AS", "water")},
                    {"msgId", "m1"},
                    {"delivSt", "REPT_DELY_SUCCESS"}}));
}

// --- The real programs. The SMS centre, the CBCF, the platform of the meters, the application and
// the CHF are this test. ---

constexpr const char* kServer = "https://127.0.0.1:7869";
constexpr const char* kGateway = "https://127.0.0.1:7870";

std::string settings_file(const std::string& name, const json& more) {
    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/" + name + ".json");
    auto config = json::parse(in);
    config.merge_patch(more);
    const auto file = std::string(::testing::TempDir()) + name + "-msg-test.json";
    std::ofstream(file) << config.dump();
    return file;
}

void forget(const std::string& valkey, const std::string& pattern) {
    sw::redis::Redis redis(valkey);
    std::vector<std::string> keys;
    redis.keys(pattern, std::back_inserter(keys));
    for (const auto& key : keys) {
        redis.del(key);
    }
}

std::string message_token() {
    http2::ClientRequest req;
    req.method = "POST";
    req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=msgs-asregistration%20msgs-msgdelivery%20msgs-topiclistevent"
        "&targetNfType=AF";
    const auto resp = nf_test::test_af_client().send(req);
    return resp && resp->status == 200 ? json::parse(resp->body).value("access_token", "") : "";
}

TEST(MessagesEndToEnd, AnApplicationReachesPhonesMetersAGroupAndAnArea) {
    const auto valkey = clean_valkey();
    if (valkey.empty()) {
        GTEST_SKIP() << "no Valkey";
    }
    forget(valkey, "msgin5g-test*");
    forget(valkey, "msggw-test*");
    boost::asio::io_context ioc;
    http2::Server others(ioc,
                         "127.0.0.1",
                         0,
                         {.cert_path = CERTS_DIR "/af/cert.pem",
                          .key_path = CERTS_DIR "/af/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}});
    std::mutex mutex;
    std::map<std::string, std::vector<json>> got; // by path
    const auto note = [&](const std::string& path, int status, const json& answer) {
        others.add_route("POST", path, [&, path, status, answer](const http2::Request& req) {
            const std::scoped_lock lock(mutex);
            got[path].push_back(json::parse(req.body));
            return http2::Response::json(status, answer.dump());
        });
    };
    note("/smsc-admin/v1/messages", 202, {{"id", "17"}});
    note("/meters", 200, json::object());
    note("/cbcf/v1/warnings", 201, json::object());
    note("/water", 200, json::object());
    note("/nchf-convergedcharging/v3/chargingdata", 201, {{"invocationSequenceNumber", 1}});
    others.add_route("GET", "/smsc-admin/v1/messages/{id}", [](const http2::Request&) {
        return http2::Response::json(200, json{{"id", "17"}, {"state", "delivered"}}.dump());
    });
    others.start();
    const std::jthread serving([&ioc] { ioc.run(); });
    struct Stop {
        boost::asio::io_context& ioc;
        ~Stop() { ioc.stop(); }
    } const stop{ioc};
    const auto here = "https://127.0.0.1:" + std::to_string(others.local_port());
    const auto has = [&](const std::string& path, std::size_t count) {
        return nf_test::wait_until_ready(
            [&] {
                const std::scoped_lock lock(mutex);
                return got[path].size() >= count;
            },
            10s);
    };

    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    ASSERT_FALSE(token_of(nf_test::kTestAfInstanceId).empty());
    ASSERT_TRUE(nf_test::register_chf());
    http2::ClientRequest smsc;
    smsc.method = "PUT";
    smsc.url = std::string(nf_test::kTestNrfBase) +
               "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-0000000005c0";
    smsc.headers.emplace("content-type", "application/json");
    smsc.body = json{{"nfInstanceId", "00000000-0000-4000-8000-0000000005c0"},
                     {"nfType", "SMS_IWMSC"},
                     {"nfStatus", "REGISTERED"},
                     {"ipv4Addresses", {"127.0.0.1"}}}
                    .dump();
    ASSERT_TRUE(nf_test::test_af_client().send(smsc));

    // The SEAL server knows the message server by its NF instance ID.
    constexpr const char* kServerId = "6c9e5f3a-1d2b-4c8e-9a10-000000001107";
    sw::redis::Redis(valkey).set("msgin5g-test:instance-id", kServerId);
    auto services = services_setting(nf_test::kTestAfInstanceId, kServerId);
    services[0]["users"][1]["val_ue_id"] = kPump;
    services[0]["users"].push_back({{"val_ue_id", "97150000002@sms.example"}});
    settings_of_seal(valkey, services, json::array());
    nf_test::SpawnedProcess seal(SEAL_PATH);
    ::unsetenv("SEAL_CONFIG_FILE");

    auto server_settings = directory_setting(nf_test::kTestAfInstanceId, kGateway);
    server_settings.update({{"redis_url", valkey},
                            {"state_name", "msgin5g-test"},
                            {"retry_seconds", 1},
                            {"exposure_charging", {{"enabled", true}, {"chf_base_url", here}}}});
    ::setenv("MSGIN5G_CONFIG_FILE", settings_file("msgin5g", server_settings).c_str(), 1);
    nf_test::SpawnedProcess server(MSGIN5G_PATH);
    ::unsetenv("MSGIN5G_CONFIG_FILE");
    auto gateway_settings = gateway_setting(here + "/meters");
    gateway_settings.update({{"redis_url", valkey},
                             {"state_name", "msggw-test"},
                             {"smsc_base_url", here},
                             {"smsc_caller", "af"},
                             {"cbcf_base_url", here},
                             {"sms_report_seconds", 1}});
    ::setenv("MSGGW_CONFIG_FILE", settings_file("msggw", gateway_settings).c_str(), 1);
    std::optional<nf_test::SpawnedProcess> gateway(std::in_place, MSGGW_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7869));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7870));
    ASSERT_TRUE(nf_test::wait_registered("AF", "ss-gm"));
    ASSERT_TRUE(nf_test::wait_registered("AF", "msgg-l3gdelivery"));
    std::string token;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            token = message_token();
            return !token.empty();
        },
        10s));

    Asker ask;
    const std::string send = std::string(kServer) + "/msgs-msgdelivery/v1/deliver-as-message";
    const std::string registrations =
        std::string(kServer) + "/msgs-asregistration/v1/registrations";
    EXPECT_EQ(ask("", "POST", send, message(at("UE", kPhone), "m0")).status, 401);
    EXPECT_EQ(ask(token, "POST", send, message(at("UE", kPhone), "m0")).status, 403)
        << "the application is not registered";
    EXPECT_EQ(ask(token, "POST", registrations, {{"asSvcId", "gas"}}).status, 403);
    const auto made =
        ask(token, "POST", registrations, {{"asSvcId", "water"}, {"targetUri", here + "/water"}});
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_EQ(json::parse(made.body).at("result").at("status"), 201);

    // 23.554 8.7.1: to a phone, with a report when it has the SMS.
    const auto sent = ask(token, "POST", send, message(at("UE", kPhone), "m1", true, true));
    ASSERT_EQ(sent.status, 200) << sent.body;
    EXPECT_FALSE(json::parse(sent.body).contains("status")) << sent.body;
    ASSERT_TRUE(has("/smsc-admin/v1/messages", 1));
    ASSERT_TRUE(has("/water", 1)) << "the report";
    EXPECT_EQ(got["/water"][0].at("delivSt"), "REPT_DELY_SUCCESS");
    EXPECT_EQ(got["/water"][0].at("msgId"), "m1");

    // To an area, and to a group of the SEAL server: one meter and one phone.
    EXPECT_EQ(ask(token, "POST", send, message(at("BC", "harbour"), "m2")).status, 200);
    ASSERT_TRUE(has("/cbcf/v1/warnings", 1));
    const auto group_made =
        ask(token_of(nf_test::kTestAfInstanceId),
            "POST",
            "/ss-gm/v1/group-documents",
            group("pumps",
                  {{"members", {{{"valUeId", kPump}}, {{"valUeId", "97150000002@sms.example"}}}}}));
    ASSERT_EQ(group_made.status, 201) << group_made.body;
    const auto to_group = ask(token, "POST", send, message(at("GROUP", "pumps"), "m3"));
    EXPECT_FALSE(json::parse(to_group.body).contains("status")) << to_group.body;
    ASSERT_TRUE(has("/meters", 1));
    ASSERT_TRUE(has("/smsc-admin/v1/messages", 2));
    EXPECT_EQ(got["/smsc-admin/v1/messages"][1].at("gpsi"), "msisdn-97150000002");

    // Nobody knows it: no delivery and no price.
    const auto lost = ask(token, "POST", send, message(at("UE", "x@nowhere.example"), "m4"));
    EXPECT_EQ(json::parse(lost.body).at("status"), "DELY_FAILED");

    // A phone and a meter answer.
    EXPECT_EQ(ask("",
                  "POST",
                  std::string(kGateway) + "/msggw/v1/sms",
                  {{"from", "msisdn-97150000001"}, {"number", "800100"}, {"text", "done"}})
                  .status,
              204);
    EXPECT_EQ(ask("",
                  "POST",
                  std::string(kGateway) + "/msggw/v1/messages",
                  {{"from", kPump}, {"to", "water"}, {"id", "9"}, {"payload", "low"}})
                  .status,
              204);
    EXPECT_EQ(ask("",
                  "POST",
                  std::string(kGateway) + "/msggw/v1/messages",
                  {{"from", "x@other.example"}, {"to", "water"}, {"id", "9"}, {"payload", "low"}})
                  .status,
              403);
    ASSERT_TRUE(has("/water", 3));
    EXPECT_EQ(got["/water"][1].at("payload"), "done");
    EXPECT_EQ(got["/water"][1].at("oriAddr").at("addr"), kPhone);
    EXPECT_EQ(got["/water"][2].at("payload"), "low");

    // The gateway is away: the message waits, and is there once when it is back.
    gateway.reset();
    const auto waits = ask(token, "POST", send, message(at("UE", kPump), "m5", true));
    EXPECT_EQ(json::parse(waits.body).value("status", ""), "DELY_STORED") << waits.body;
    gateway.emplace(MSGGW_PATH);
    ::unsetenv("MSGGW_CONFIG_FILE");
    ASSERT_TRUE(has("/meters", 2));
    EXPECT_EQ(got["/meters"][1].at("id"), "m5");

    // TS 32.254: one unit for each message that the server took, none for the lost one.
    const std::string charging = "/nchf-convergedcharging/v3/chargingdata";
    ASSERT_TRUE(has(charging, 5));
    std::this_thread::sleep_for(500ms);
    const std::scoped_lock lock(mutex);
    EXPECT_EQ(got[charging].size(), 5U);
    int units = 0;
    for (const auto& event : got[charging]) {
        units += event.at("multipleUnitUsage")
                     .at(0)
                     .at("usedUnitContainer")
                     .at(0)
                     .at("serviceSpecificUnits")
                     .get<int>();
    }
    EXPECT_EQ(units, 4);
    EXPECT_EQ(got[charging][0].at("multipleUnitUsage").at(0).at("ratingGroup"), 37);
}

} // namespace
