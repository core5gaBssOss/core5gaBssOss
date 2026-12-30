// ADR-1004: the price of data follows the load of its slice, from end to end: the NWDAF gets the
// counts of the NSACF, tells the CHF, and the next grant has the other price. Real nrf, nwdaf and
// chf; the test brings the counts as the MFAF does, and is the SMF, the catalogue and the balance.
// The facts are in Valkey; without one the test is skipped, not passed.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <unistd.h>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
namespace http2 = sbi_core::http2;
using namespace std::chrono_literals;

namespace {

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// A price of 1 EUR for `mb` while `fact` of the slice is in `range`.
json price(const std::string& id, int rating_group, int mb, const char* fact, const json& range) {
    const auto value = [](const char* name, const json& v) {
        return json{{"name", name},
                    {"productSpecCharacteristicValue", json::array({json{{"value", v}}})}};
    };
    return {{"id", id},
            {"name", id},
            {"price", {{"value", 1.0}, {"unit", "EUR"}}},
            {"unitOfMeasure", {{"amount", mb}, {"units", "MB"}}},
            {"prodSpecCharValueUse",
             json::array({value("ratingGroup", rating_group),
                          value("chargingScope", {{std::string("fact.") + fact, range}})})}};
}

// The catalogue and the balance.
class Bss {
public:
    Bss() : server_(ioc_, "127.0.0.1", 0, test_tls()) {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        std::map<std::string, json> prices{
            {"quiet", price("quiet", 31, 3, "slice-load", {{"max", 30}})},
            {"busy", price("busy", 31, 1, "slice-load", {{"min", 31}})},
            {"few", price("few", 32, 1, "slice-ues", {{"max", 49}})},
            {"stadium", price("stadium", 32, 2, "slice-ues", {{"min", 50}})},
            {"green", price("green", 33, 4, "wh-per-gb", {{"max", 1}})},
            {"grey", price("grey", 33, 1, "wh-per-gb", {{"min", 1.01}})}};
        json guarded = price("guarded", 34, 1, "none", json());
        guarded["prodSpecCharValueUse"][1] = {
            {"name", "refuseIf"},
            {"productSpecCharacteristicValue",
             json::array(
                 {{{"value", {{"fact", "strange"}, {"is", true}, {"message", "Is this you?"}}}}})}};
        prices.emplace("guarded", guarded);
        json offering{{"id", "o"},
                      {"name", "By load"},
                      {"isSellable", true},
                      {"lifecycleStatus", "Active"},
                      {"productOfferingPrice", json::array()}};
        json all = json::array();
        for (const auto& [id, one] : prices) {
            offering["productOfferingPrice"].push_back({{"id", id}});
            all.push_back(one);
        }
        const auto answer = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route("GET", catalog + "/productOffering", answer(json::array({offering})));
        server_.add_route("GET", catalog + "/productOfferingPrice", answer(all));
        server_.add_route(
            "GET", catalog + "/productOfferingPrice/{id}", [prices](const http2::Request& req) {
                return http2::Response::json(200, prices.at(req.path_params.at("id")).dump());
            });
        server_.add_route("GET", prepay + "/bucket", answer(json::array()));
        server_.add_route("POST", prepay + "/reserveBalance", [](const http2::Request& req) {
            auto body = json::parse(req.body);
            body["id"] = "r";
            body["status"] = "completed";
            return http2::Response::json(201, body.dump());
        });
        server_.add_route("POST", "/smsc-admin/v1/messages", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            texts_.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 202;
            return resp;
        });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Bss() {
        ioc_.stop();
        thread_.join();
    }
    Bss(const Bss&) = delete;
    Bss& operator=(const Bss&) = delete;
    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    json texts() {
        const std::lock_guard lock(mutex_);
        return texts_;
    }

private:
    std::mutex mutex_;
    json texts_ = json::array();
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
};

} // namespace

TEST(NwdafChargingFacts, ThePriceFollowsTheLoadOfTheSlice) {
    const char* set = std::getenv("NWDAF_REDIS_URL");
    try {
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379").ping();
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    std::ostringstream sd; // a slice of this run: earlier reports and facts stay in Valkey
    sd << std::hex << std::setw(6) << std::setfill('0')
       << (std::chrono::system_clock::now().time_since_epoch() / 1ms) % 0xffffff;
    const json slice{{"sst", 8}, {"sd", sd.str()}};

    Bss bss;
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    nf_test::register_test_af();
    ::setenv("CHF_PRODUCT_CATALOG_BASE", bss.base().c_str(), 1);
    ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss.base().c_str(), 1);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
    ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7784));

    std::ifstream in(CONFIG_DIR "/nwdaf.json");
    auto config = json::parse(in);
    auto quota = slice;
    quota["max_ues"] = 100;
    config["data_collection"]["slice_quotas"] = json::array({quota});
    config["charging_facts"]["enabled"] = true;
    const auto car = "imsi-99970177" + std::to_string(::getpid() % 9'000'000 + 1'000'000);
    config["location_facts"] = {
        {"enabled", true},
        {"still_after_seconds", 4},
        {"things", json::array({{{"supi_prefix", "imsi-99970177"}, {"area", {"00000A"}}}})}};
    const auto file = std::filesystem::temp_directory_path() /
                      ("charging-facts-nwdaf-" + std::to_string(::getpid()));
    std::ofstream(file) << config.dump();
    ::setenv("NWDAF_CONFIG_FILE", file.c_str(), 1);
    nf_test::SpawnedProcess nwdaf(NWDAF_PATH);
    ::unsetenv("NWDAF_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7798));

    http2::Client client(test_tls());
    nf_test::attach_test_tokens(client);
    const auto post = [&](const std::string& url, const json& body) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client.send(req);
        return resp ? *resp : http2::ClientResponse{};
    };
    const auto nsacf_counts = [&](int phones) {
        const json report{
            {"report",
             {{"eventFilter", slice},
              {"sliceStautsInfo", {{"reachedNumUes", {{"numericValNumUes", phones}}}}}}}};
        const auto taken = post(
            "https://127.0.0.1:7798/nwdaf-inbound/v1/notifications/nsacf_ues",
            {{"dataAnaNotif", {{"dataNotif", {{"nsacfEventNotifs", json::array({report})}}}}}});
        ASSERT_EQ(taken.status, 204) << taken.body;
    };
    // What a new session in the slice gets for 1 EUR, in MB. 0: no price.
    const auto granted = [&](int rating_group) -> int {
        const auto created = post(
            "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata",
            {{"nfConsumerIdentification", {{"nodeFunctionality", "SMF"}}},
             {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
             {"invocationSequenceNumber", 1},
             {"subscriberIdentifier", "imsi-999701004000001"},
             {"pDUSessionChargingInformation",
              {{"pduSessionInformation",
                {{"pduSessionID", 5},
                 {"dnnId", "internet"},
                 {"networkSlicingInfo", {{"sNSSAI", slice}}}}}}},
             {"multipleUnitUsage", json::array({json{{"ratingGroup", rating_group}}})}});
        const auto body = json::parse(created.body, nullptr, false);
        const auto unit = body.value(json::json_pointer("/multipleUnitInformation/0/grantedUnit"),
                                     json::object());
        return static_cast<int>(unit.value("totalVolume", 0) / 1'000'000);
    };

    EXPECT_EQ(granted(31), 0) << "nothing is known of the load yet";
    ASSERT_NO_FATAL_FAILURE(nsacf_counts(10));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return granted(31) == 3; }, 15s)) << granted(31);
    EXPECT_EQ(granted(32), 1);

    // 90 phones: the mean of the last periods, 50 percent, is over 30.
    ASSERT_NO_FATAL_FAILURE(nsacf_counts(90));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return granted(31) == 1; }, 15s)) << granted(31);
    EXPECT_EQ(granted(32), 2);

    // ADR-1008: a slice that carries much needs little energy for each GB, by the model of
    // config/nwdaf.json (120 W and 300 J for a GB): 9.68 Wh at 100 Mbit/s, below 1 at 9.9 Gbit/s.
    const auto smf_measures = [&](const char* rate) {
        const auto taken =
            post("https://127.0.0.1:7798/nwdaf-inbound/v1/qos-mon",
                 {{"notifId", "n"},
                  {"eventNotifs",
                   json::array(
                       {{{"event", "QOS_MON"},
                         {"timeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
                         {"snssai", slice},
                         {"dlDataRate", rate}}})}});
        ASSERT_EQ(taken.status, 204) << taken.body;
    };
    ASSERT_NO_FATAL_FAILURE(smf_measures("100 Mbps"));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return granted(33) == 1; }, 15s)) << granted(33);
    ASSERT_NO_FATAL_FAILURE(smf_measures("9900 Mbps"));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return granted(33) == 4; }, 15s)) << granted(33);

    // ADR-1012: a listed car moves, leaves its area and stands; of another phone nothing is told.
    sbi_core::OAuth2Client tokens(nf_test::test_af_client(),
                                  std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                  nf_test::kTestAfInstanceId,
                                  "chf-admin",
                                  "CHF");
    const auto fact = [&](const std::string& supi, const char* name) -> json {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7784/chf-admin/v1/facts/" + supi;
        req.headers.emplace("authorization", "Bearer " + tokens.get_bearer_token().value_or(""));
        const auto resp = client.send(req);
        const auto facts = json::parse(resp ? resp->body : "", nullptr, false);
        return facts.is_object() ? facts.value(name, json()) : json("no answer");
    };
    const auto comes = [&](const std::string& supi, const char* cell, const char* tac) {
        const json plmn{{"mcc", "999"}, {"mnc", "70"}};
        const json report{{"type", "LOCATION_REPORT"},
                          {"state", {{"active", true}}},
                          {"timeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
                          {"supi", supi},
                          {"location",
                           {{"nrLocation",
                             {{"tai", {{"plmnId", plmn}, {"tac", tac}}},
                              {"ncgi", {{"plmnId", plmn}, {"nrCellId", cell}}}}}}}};
        const json one{{"notifyCorrelationId", "amf"}, {"reportList", json::array({report})}};
        const auto taken =
            post("https://127.0.0.1:7798/nwdaf-inbound/v1/notifications/amf",
                 {{"dataAnaNotif", {{"dataNotif", {{"amfEventNotifs", json::array({one})}}}}}});
        ASSERT_EQ(taken.status, 204) << taken.body;
    };
    const std::string person = "imsi-999701004000001";
    ASSERT_NO_FATAL_FAILURE(comes(person, "000000001", "00000a"));
    ASSERT_NO_FATAL_FAILURE(comes(person, "000000002", "00000b"));
    ASSERT_NO_FATAL_FAILURE(comes(car, "000000001", "00000a"));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return fact(car, "outside") == false; }, 10s));
    EXPECT_TRUE(fact(car, "moves").is_null()) << "one cell is no movement";
    ASSERT_NO_FATAL_FAILURE(comes(car, "000000001", "00000a"));
    ASSERT_NO_FATAL_FAILURE(comes(car, "000000002", "00000b"));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return fact(car, "moves") == true; }, 3s));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return fact(car, "outside") == true; }, 3s));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return fact(car, "moves").is_null(); }, 8s))
        << "it stands";
    EXPECT_TRUE(fact(person, "moves").is_null());
    EXPECT_TRUE(fact(person, "outside").is_null());
}

// ADR-1008: the SMF tells the CHF that a phone has to wait, until the wait is over.
TEST(SmfChargingFacts, APhoneThatWasToldToWaitIsKnownUntilItMayComeAgain) {
    const char* set = std::getenv("CHF_REDIS_URL");
    try {
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379").ping();
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    Bss bss;
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    nf_test::register_test_af();
    ::setenv("CHF_PRODUCT_CATALOG_BASE", bss.base().c_str(), 1);
    ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss.base().c_str(), 1);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
    ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7784));

    std::ifstream in(CONFIG_DIR "/smf.json");
    auto config = json::parse(in);
    config["congestion_control"] =
        json::array({json{{"dnn", "ims"},
                          {"sessions_per_minute", 0},
                          {"back_off_seconds", {{"from", 6}, {"to", 6}}}}});
    config["charging_facts"]["enabled"] = true;
    const auto file = std::filesystem::temp_directory_path() /
                      ("charging-facts-smf-" + std::to_string(::getpid()));
    std::ofstream(file) << config.dump();
    ::setenv("SMF_CONFIG_FILE", file.c_str(), 1);
    nf_test::SpawnedProcess smf(SMF_PATH);
    ::unsetenv("SMF_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7779));

    http2::Client client(test_tls());
    nf_test::attach_test_tokens(client);
    const auto run =
        std::to_string(std::chrono::system_clock::now().time_since_epoch() / 1us % 1'000'000'000);
    const auto supi = "imsi-999702" + std::string(9 - run.size(), '0') + run;
    sbi_core::OAuth2Client tokens(nf_test::test_af_client(),
                                  std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                  nf_test::kTestAfInstanceId,
                                  "chf-admin",
                                  "CHF");
    std::string last;
    const auto told_to_wait = [&]() -> json {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7784/chf-admin/v1/facts/" + supi;
        req.headers.emplace("authorization", "Bearer " + tokens.get_bearer_token().value_or(""));
        const auto resp = client.send(req);
        last = resp ? std::to_string(resp->status) + " " + resp->body : resp.error();
        const auto facts = json::parse(resp ? resp->body : "", nullptr, false);
        return facts.is_object() ? facts.value("told-to-wait", json()) : facts;
    };
    EXPECT_TRUE(told_to_wait().is_null());

    sbi_core::multipart::Part data;
    data.content_type = "application/json";
    data.body = json{{"servingNfId", "00000000-0000-4000-8000-0000000000aa"},
                     {"servingNetwork", {{"mcc", "999"}, {"mnc", "70"}}},
                     {"anType", "3GPP_ACCESS"},
                     {"ratType", "NR"},
                     {"smContextStatusUri", "https://example.com/sm-status"},
                     {"supi", supi},
                     {"pduSessionId", 5},
                     {"dnn", "ims"},
                     {"sNssai", {{"sst", 1}}},
                     {"n1SmMsg", {{"contentId", "n1SmMsg"}}}}
                    .dump();
    sbi_core::multipart::Part n1;
    n1.content_type = "application/vnd.3gpp.5gnas";
    n1.content_id = "n1SmMsg";
    n1.body = "\x2E\x05\x01\xC1";
    const auto encoded = sbi_core::multipart::encode({data, n1});
    http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";
    req.headers.emplace("content-type", encoded.content_type_header);
    req.body = encoded.body;
    const auto refused = client.send(req);
    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(refused->status, 503) << refused->body;

    EXPECT_TRUE(nf_test::wait_until_ready([&] { return told_to_wait() == json(true); }, 5s))
        << last;
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return told_to_wait().is_null(); }, 15s))
        << "the wait is over";
}

// ADR-1011, "Strange use stops": the use is stopped, the customer is asked once, and without an
// answer it goes on. The test is the NWDAF, the SMSC and the customer.
TEST(StrangeUse, TheCustomerIsAskedAndSilenceMeansGoOn) {
    const char* set = std::getenv("CHF_REDIS_URL");
    try {
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379").ping();
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    Bss bss;
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    nf_test::register_test_af();
    nf_test::register_test_nf("00000000-0000-4000-8000-00000000005c", "SMS_IWMSC");
    std::ifstream in(CONFIG_DIR "/chf.json");
    auto config = json::parse(in);
    config["strange_use"].update({{"enabled", true},
                                  {"hold_seconds", 4},
                                  {"quiet_seconds", 8},
                                  {"smsc_base_url", bss.base()}});
    const auto file =
        std::filesystem::temp_directory_path() / ("strange-use-chf-" + std::to_string(::getpid()));
    std::ofstream(file) << config.dump();
    ::setenv("CHF_CONFIG_FILE", file.c_str(), 1);
    ::setenv("CHF_PRODUCT_CATALOG_BASE", bss.base().c_str(), 1);
    ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss.base().c_str(), 1);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ::unsetenv("CHF_CONFIG_FILE");
    ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
    ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7784));

    http2::Client client(test_tls());
    nf_test::attach_test_tokens(client);
    sbi_core::OAuth2Client tokens(nf_test::test_af_client(),
                                  std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                  nf_test::kTestAfInstanceId,
                                  "chf-admin",
                                  "CHF");
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return tokens.get_bearer_token().has_value(); }, 20s));
    const auto run =
        std::to_string(std::chrono::system_clock::now().time_since_epoch() / 1us % 1'000'000'000);
    const auto who = [&](const char* mnc) {
        return std::string("imsi-999") + mnc + "0" + std::string(9 - run.size(), '0') + run;
    };
    const auto call = [&](const char* method, const std::string& path, const json& body) {
        http2::ClientRequest req;
        req.method = method;
        req.url = "https://127.0.0.1:7784" + path;
        req.headers.emplace("content-type", "application/json");
        if (path.starts_with("/chf-admin")) {
            req.headers.emplace("authorization", "Bearer " + *tokens.get_bearer_token());
        }
        req.body = body.dump();
        const auto resp = client.send(req);
        return resp ? *resp : http2::ClientResponse{};
    };
    const auto looks_strange = [&](const std::string& supi) {
        EXPECT_EQ(
            call("PUT", "/chf-admin/v1/facts/" + supi + "/use-looks-strange", {{"value", true}})
                .status,
            204);
    };
    const auto answers = [&](const std::string& supi, const char* text) {
        return call("POST", "/chf-admin/v1/strange-use/answers", {{"supi", supi}, {"text", text}})
            .status;
    };
    const auto served = [&](const std::string& supi) {
        const auto created = call(
            "POST",
            "/nchf-convergedcharging/v3/chargingdata",
            {{"nfConsumerIdentification", {{"nodeFunctionality", "SMF"}}},
             {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
             {"invocationSequenceNumber", 1},
             {"subscriberIdentifier", supi},
             {"multipleUnitUsage", json::array({json{{"ratingGroup", 34}}})}});
        return created.body.find("grantedUnit") != std::string::npos;
    };

    const auto silent = who("70");
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return served(silent); }, 20s));
    EXPECT_EQ(answers(silent, "1"), 404) << "nobody asked";
    looks_strange(silent);
    EXPECT_FALSE(served(silent));
    EXPECT_FALSE(served(silent));
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !bss.texts().empty(); }, 10s));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return served(silent); }, 8s)) << "it goes on";
    looks_strange(silent);
    EXPECT_TRUE(served(silent)) << "not stopped again so soon";
    EXPECT_EQ(bss.texts(), json::array({{{"supi", silent}, {"text", "Is this you?"}}})) << "once";
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            looks_strange(silent);
            return !served(silent);
        },
        12s))
        << "later it is asked again";
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return bss.texts().size() == 2; }, 10s));

    const auto owner = who("71");
    looks_strange(owner);
    EXPECT_FALSE(served(owner));
    EXPECT_EQ(answers(owner, "what?"), 400);
    EXPECT_FALSE(served(owner));
    EXPECT_EQ(answers(owner, " 1 yes"), 204);
    EXPECT_TRUE(served(owner)) << "at once";

    const auto victim = who("72");
    looks_strange(victim);
    EXPECT_FALSE(served(victim));
    EXPECT_EQ(answers(victim, "2"), 204);
    std::this_thread::sleep_for(6s);
    EXPECT_FALSE(served(victim)) << "longer than the four seconds";
    EXPECT_EQ(answers(victim, "1"), 204);
    EXPECT_TRUE(served(victim));
}
