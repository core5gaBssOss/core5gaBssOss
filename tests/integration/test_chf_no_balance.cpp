// ADR-0830: the CHF tells a subscriber without balance from a balance system that does not answer.
// Real nrf and chf processes; the product catalogue and balance management are scripted here.
// TS 32.291 V19.4.0 resultCode QUOTA_LIMIT_REACHED: "the end user's account could not cover the
// requested service".

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

const std::string kCharging = "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata";
constexpr std::uint16_t kTmfPort = 19995;

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

enum class Balance { Covers, OneMinute, TooLow, Down };
constexpr double kMinutePrice = 0.06;

// One price for rating group 10, one a minute for 12, granted five at a time (ADR-0989), and a
// balance the test sets.
class ScriptedBss {
public:
    ScriptedBss() : server_(ioc_, "127.0.0.1", kTmfPort, test_tls()) {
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
        const auto one = [](const char* name, const json& value) {
            return json{{"name", name},
                        {"productSpecCharacteristicValue", json::array({json{{"value", value}}})}};
        };
        const json calls{{"id", "price-12"},
                         {"name", "Calls"},
                         {"price", {{"value", kMinutePrice}, {"unit", "USD"}}},
                         {"unitOfMeasure", {{"amount", 1.0}, {"units", "MIN"}}},
                         {"prodSpecCharValueUse",
                          json::array({one("ratingGroup", 12), one("unitsPerGrant", 5)})}};
        json call_offering = offering;
        call_offering["id"] = "offering-12";
        call_offering["productOfferingPrice"] = json::array({json{{"id", "price-12"}}});
        const auto ok = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route(
            "GET", catalog + "/productOffering", ok(json::array({offering, call_offering})));
        server_.add_route(
            "GET", catalog + "/productOfferingPrice", ok(json::array({price, calls})));
        server_.add_route("GET",
                          catalog + "/productOfferingPrice/{id}",
                          [price, calls](const http2::Request& req) {
                              return http2::Response::json(
                                  200,
                                  (req.path_params.at("id") == "price-12" ? calls : price).dump());
                          });
        server_.add_route("GET", prepay + "/bucket", ok(json::array()));
        server_.add_route("POST", prepay + "/reserveBalance", [this](const http2::Request& req) {
            if (balance == Balance::Down) {
                return http2::Response::json(500, "{}");
            }
            auto body = json::parse(req.body);
            body["id"] = "reserve-1";
            const double amount = body.at("amount").at("amount").get<double>();
            body["status"] = balance == Balance::Covers || amount < 0 ||
                                     (balance == Balance::OneMinute && amount <= kMinutePrice)
                                 ? "completed"
                                 : "failed";
            if (amount > 0 && body["status"] == "completed") {
                held = amount;
            }
            return http2::Response::json(201, body.dump());
        });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~ScriptedBss() {
        ioc_.stop();
        thread_.join();
    }
    ScriptedBss(const ScriptedBss&) = delete;
    ScriptedBss& operator=(const ScriptedBss&) = delete;

    std::atomic<Balance> balance{Balance::Covers};
    std::atomic<double> held{0.0}; // by the last reservation

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
};

// The MultipleUnitInformation the CHF answers a charging request with.
json unit_information(http2::Client& client,
                      const std::string& url,
                      int sequence,
                      std::string* location = nullptr,
                      int rating_group = 10) {
    http2::ClientRequest req;
    req.method = "POST";
    req.url = url;
    req.headers.emplace("content-type", "application/json");
    req.body =
        json{{"nfConsumerIdentification", {{"nodeFunctionality", "SMF"}}},
             {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
             {"invocationSequenceNumber", sequence},
             {"subscriberIdentifier", "imsi-999700000000830"},
             {"multipleUnitUsage", json::array({{{"ratingGroup", rating_group}}})}}
            .dump();
    const auto resp = client.send(req);
    if (!resp || resp->status / 100 != 2) {
        ADD_FAILURE() << (resp ? resp->body : "no answer");
        return json::object();
    }
    if (const auto it = resp->headers.find("location");
        location != nullptr && it != resp->headers.end()) {
        *location = it->second;
    }
    return json::parse(resp->body).at("multipleUnitInformation").at(0);
}

} // namespace

TEST(ChfNoBalance, OnlyAnEmptyAccountIsReportedAsQuotaLimitReached) {
    ScriptedBss bss;
    nf_test::SpawnedProcess nrf(NRF_PATH);
    const auto base = "https://127.0.0.1:" + std::to_string(kTmfPort);
    ::setenv("CHF_PRODUCT_CATALOG_BASE", base.c_str(), 1);
    ::setenv("CHF_BALANCE_MANAGEMENT_BASE", base.c_str(), 1);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
    ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");

    http2::Client client(test_tls());
    nf_test::attach_test_tokens(client);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            http2::ClientRequest probe;
            probe.method = "POST";
            probe.url = kCharging;
            return client.send(probe).has_value();
        },
        std::chrono::seconds(20)))
        << "chf never became reachable";

    std::string location;
    const auto granted = unit_information(client, kCharging, 1, &location);
    const auto update = kCharging + location.substr(location.rfind('/')) + "/update";
    EXPECT_EQ(granted.at("grantedUnit").at("totalVolume"), 1'000'000);
    EXPECT_FALSE(granted.contains("resultCode"));

    // ADR-0989: five minutes at once, one when the balance has no more, and the money for just
    // these.
    const auto five = unit_information(client, kCharging, 1, nullptr, 12);
    EXPECT_EQ(five.at("grantedUnit").at("time"), 300);
    EXPECT_NEAR(bss.held, 5 * kMinutePrice, 1e-9);
    bss.balance = Balance::OneMinute;
    const auto last = unit_information(client, kCharging, 1, nullptr, 12);
    EXPECT_EQ(last.at("grantedUnit").at("time"), 60);
    EXPECT_NEAR(bss.held, kMinutePrice, 1e-9);

    bss.balance = Balance::TooLow;
    EXPECT_FALSE(unit_information(client, kCharging, 1, nullptr, 12).contains("grantedUnit"));
    for (const auto& answer :
         {unit_information(client, kCharging, 1), unit_information(client, update, 2)}) {
        EXPECT_FALSE(answer.contains("grantedUnit"));
        EXPECT_EQ(answer.value("resultCode", ""), "QUOTA_LIMIT_REACHED");
    }

    bss.balance = Balance::Down;
    const auto down = unit_information(client, kCharging, 1);
    EXPECT_FALSE(down.contains("grantedUnit"));
    EXPECT_FALSE(down.contains("resultCode")) << "a failed balance system is not an empty account";
}
