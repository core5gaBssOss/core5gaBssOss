// ADR-1004: the price of data follows the load of its slice, from end to end: the NWDAF gets the
// counts of the NSACF, tells the CHF, and the next grant has the other price. Real nrf, nwdaf and
// chf; the test brings the counts as the MFAF does, and is the SMF, the catalogue and the balance.
// The facts are in Valkey; without one the test is skipped, not passed.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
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
        const std::map<std::string, json> prices{
            {"quiet", price("quiet", 31, 3, "slice-load", {{"max", 30}})},
            {"busy", price("busy", 31, 1, "slice-load", {{"min", 31}})},
            {"few", price("few", 32, 1, "slice-ues", {{"max", 49}})},
            {"stadium", price("stadium", 32, 2, "slice-ues", {{"min", 50}})}};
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

private:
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
}
