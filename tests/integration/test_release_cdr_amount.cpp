// ADR-0849: a bill is made from the session's Release CDR, so that row carries what the session
// cost and in which currency, not what was held for it. Real nrf and chf with their CDR store; the
// product catalogue and the balance management are scripted here. 1 MB costs 1 USD.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>

#include "cap_test_gsmssf.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

const std::string kChf = "https://127.0.0.1:7784";
const std::string kCharging = kChf + "/nchf-convergedcharging/v3/chargingdata";

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Bss {
public:
    Bss() : server_(ioc_, "127.0.0.1", 0, test_tls()) {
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
        auto other = price; // a service of its own, at three times the price
        other["id"] = "price-11";
        other["price"]["value"] = 3.0;
        other["prodSpecCharValueUse"][0]["productSpecCharacteristicValue"][0]["value"] = 11;
        auto calls = price; // 1 USD a minute, for CAMEL service key 20
        calls["id"] = "price-20";
        calls["unitOfMeasure"] = {{"amount", 1.0}, {"units", "MIN"}};
        calls["prodSpecCharValueUse"][0]["productSpecCharacteristicValue"][0]["value"] = 20;
        const json offering{
            {"id", "offering-10"},
            {"name", "Data"},
            {"isSellable", true},
            {"lifecycleStatus", "Active"},
            {"productOfferingPrice",
             json::array({{{"id", "price-10"}}, {{"id", "price-11"}}, {{"id", "price-20"}}})}};
        const auto answer = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route("GET", catalog + "/productOffering", answer(json::array({offering})));
        server_.add_route(
            "GET", catalog + "/productOfferingPrice", answer(json::array({price, other, calls})));
        server_.add_route("GET",
                          catalog + "/productOfferingPrice/{id}",
                          [price, other, calls](const http2::Request& req) {
                              return http2::Response::json(
                                  200,
                                  (req.path_params.at("id") == "price-11"   ? other
                                   : req.path_params.at("id") == "price-20" ? calls
                                                                            : price)
                                      .dump());
                          });
        server_.add_route("GET", prepay + "/bucket", answer(json::array()));
        for (const char* action : {"/reserveBalance", "/adjustBalance"}) {
            server_.add_route("POST", prepay + action, [](const http2::Request& req) {
                auto body = json::parse(req.body);
                body["id"] = "action-1";
                body["status"] = "completed";
                return http2::Response::json(201, body.dump());
            });
        }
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

class ReleaseCdrAmount : public ::testing::Test {
protected:
    void SetUp() override {
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nf_test::register_test_af(); // each test has a new NRF
        ::setenv("CHF_PRODUCT_CATALOG_BASE", bss_.base().c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss_.base().c_str(), 1);
        chf_.emplace(CHF_PATH);
        ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
        ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto r = post(kCharging, json::object());
                return r && r->status == 400;
            },
            20s))
            << "chf never became reachable";
    }

    std::optional<http2::ClientResponse> post(const std::string& url,
                                              const json& body,
                                              const std::string& token = {},
                                              const std::string& idempotency_key = {}) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace("content-type", "application/json");
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        if (!idempotency_key.empty()) {
            req.headers.emplace("3gpp-sbi-request-info", "idempotency-key=" + idempotency_key);
        }
        req.body = body.dump();
        const auto resp = client_.send(req);
        return resp ? std::optional(*resp) : std::nullopt;
    }

    json charging_request(const std::string& supi, int sequence, std::optional<int> used) const {
        json usage{{"ratingGroup", 10}};
        if (used) {
            usage["usedUnitContainer"] =
                json::array({{{"localSequenceNumber", sequence}, {"totalVolume", *used}}});
        }
        return {{"nfConsumerIdentification", {{"nodeFunctionality", "SMF"}}},
                {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
                {"invocationSequenceNumber", sequence},
                {"subscriberIdentifier", supi},
                {"pDUSessionChargingInformation",
                 {{"pduSessionInformation",
                   {{"pduSessionID", 5},
                    {"dnnId", "internet"},
                    {"hPlmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                    {"servingCNPlmnId", {{"mcc", "001"}, {"mnc", "01"}}}}}}},
                {"multipleUnitUsage", json::array({usage})}};
    }

    // One session that is granted 1 MB, uses `used` octets and ends.
    void session(const std::string& supi, int used) {
        const auto created = post(kCharging, charging_request(supi, 1, std::nullopt));
        ASSERT_TRUE(created.has_value());
        ASSERT_EQ(created->status, 201) << created->body;
        const auto answer = json::parse(created->body);
        granted_ = answer.at("multipleUnitInformation").at(0).at("grantedUnit").at("totalVolume");
        const auto location = created->headers.find("location");
        ASSERT_NE(location, created->headers.end());
        const auto ref = location->second.substr(location->second.rfind('/') + 1);
        const auto released =
            post(kCharging + "/" + ref + "/release", charging_request(supi, 2, used));
        ASSERT_TRUE(released.has_value());
        ASSERT_EQ(released->status, 204) << released->body;
    }

    // The subscriber's bill, once the CDR store holds `cdrs` of their final records.
    json bill(const std::string& supi, std::size_t cdrs) {
        json out;
        EXPECT_TRUE(nf_test::wait_until_ready(
            [&] {
                const auto r = post(kChf + "/internal-billing/v1/runs",
                                    {{"billingAccountId", "acc-0849"},
                                     {"billNo", "bill-0849"},
                                     {"subscriberIdentifier", supi},
                                     {"periodStart", "2020-01-01 00:00:00"},
                                     {"periodEnd", "2100-01-01 00:00:00"}},
                                    billing_tokens_.get_bearer_token().value_or(""));
                if (!r || r->status != 201) {
                    return false;
                }
                out = json::parse(r->body);
                return out.at("cdrsExamined") >= cdrs;
            },
            30s))
            << "the CDR never reached the bill: " << out.dump();
        return out;
    }

    double granted_ = 0.0;

private:
    Bss bss_;
    http2::Client client_{test_tls()};
    sbi_core::OAuth2Client billing_tokens_{nf_test::test_af_client(),
                                           std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                           nf_test::kTestAfInstanceId,
                                           "internal-billing",
                                           "CHF"};
    std::optional<nf_test::SpawnedProcess> nrf_, chf_;
};

std::string subscriber(const char* prefix) {
    const auto run = std::to_string(::getpid());
    return std::string("imsi-") + prefix + std::string(10 - run.size(), '0') + run;
}

} // namespace

TEST_F(ReleaseCdrAmount, TheBillCarriesWhatWasUsedAndItsCurrency) {
    const auto supi = subscriber("99972");
    session(supi, 250'000);
    ASSERT_GT(granted_, 250'000.0);
    const auto items = bill(supi, 1).at("appliedCustomerBillingRate");
    ASSERT_EQ(items.size(), 1U);
    const auto amount = items.at(0).at("taxExcludedAmount");
    EXPECT_NEAR(amount.at("value").get<double>(), 250'000.0 / granted_, 1e-6);
    EXPECT_EQ(amount.at("unit"), "USD");
    // ADR-0853: the final record says what was used, on which rating group and where.
    std::map<std::string, json> facts;
    for (const auto& c : items.at(0).at("characteristic")) {
        facts[c.at("name")] = c.at("value");
    }
    EXPECT_EQ(facts["usedTotalVolume"], 250'000);
    EXPECT_FALSE(facts["ratingGroup"].is_null());
    EXPECT_EQ(facts["roaming"], true);
    EXPECT_EQ(facts["servingPlmn"], "001-01");
}

// ADR-0949, found in the v0.4.0 pilot: such a session had one line on the bill, for no service.
TEST_F(ReleaseCdrAmount, EachServiceOfASessionHasItsOwnLine) {
    const auto supi = subscriber("99974");
    const auto request = [&](int sequence, const std::map<int, int>& used) {
        auto body = charging_request(supi, sequence, std::nullopt);
        body["multipleUnitUsage"] = json::array();
        for (const auto& [rating_group, octets] : used) {
            auto usage = charging_request(supi, sequence, octets).at("multipleUnitUsage").at(0);
            usage["ratingGroup"] = rating_group;
            if (sequence == 1) {
                usage.erase("usedUnitContainer");
            }
            body["multipleUnitUsage"].push_back(usage);
        }
        return body;
    };
    const auto created = post(kCharging, request(1, {{10, 0}, {11, 0}, {12, 0}}));
    ASSERT_TRUE(created.has_value());
    ASSERT_EQ(created->status, 201) << created->body;
    const double granted = json::parse(created->body)
                               .at("multipleUnitInformation")
                               .at(0)
                               .at("grantedUnit")
                               .at("totalVolume");
    const auto location = created->headers.find("location")->second;
    const auto released = post(kCharging + location.substr(location.rfind('/')) + "/release",
                               request(2, {{10, 250'000}, {11, 100'000}, {12, 0}}));
    ASSERT_TRUE(released.has_value());
    ASSERT_EQ(released->status, 204) << released->body;

    const auto items = bill(supi, 2).at("appliedCustomerBillingRate");
    ASSERT_EQ(items.size(), 2U) << items;
    std::map<int, double> cost;
    for (const auto& item : items) {
        for (const auto& c : item.at("characteristic")) {
            if (c.at("name") == "ratingGroup") {
                cost[c.at("value").get<int>()] = item.at("taxExcludedAmount").at("value");
            }
        }
    }
    ASSERT_EQ(cost.size(), 2U) << items;
    EXPECT_NEAR(cost[10], 250'000.0 / granted, 1e-6);
    EXPECT_NEAR(cost[11], 3 * 100'000.0 / granted, 1e-6);
    EXPECT_NE(items[0].at("id"), items[1].at("id"));
}

TEST_F(ReleaseCdrAmount, ASessionThatUsedNothingIsNotBilled) {
    const auto supi = subscriber("99973");
    session(supi, 0);
    EXPECT_TRUE(bill(supi, 1).at("appliedCustomerBillingRate").empty());
}

// ADR-0853: a 2G/3G call wrote no final record, so it never reached the bill.
TEST_F(ReleaseCdrAmount, ACallChargedOverCapReachesTheBill) {
    const auto supi = subscriber("99975");
    nf_test::GsmSsf gsmssf;
    ASSERT_TRUE(gsmssf.connect());
    gsmssf.send_initial_dp(/*service_key=*/20, supi.substr(5));
    ASSERT_TRUE(gsmssf.receive()) << "no answer to the InitialDP";
    gsmssf.send_final_report(30);
    ASSERT_TRUE(gsmssf.receive()) << "the CHF did not end the dialogue";
    const auto items = bill(supi, 1).at("appliedCustomerBillingRate");
    ASSERT_EQ(items.size(), 1U);
    EXPECT_EQ(items.at(0).at("name"), "Voice call");
    EXPECT_NEAR(items.at(0).at("taxExcludedAmount").at("value").get<double>(), 0.5, 1e-6);
}

// ADR-0985: a price for data says nothing about a call: it does not start, and costs nothing.
TEST_F(ReleaseCdrAmount, ACallWithAPriceForDataOnlyIsRefused) {
    const auto supi = subscriber("99978");
    nf_test::GsmSsf msc;
    ASSERT_TRUE(msc.connect());
    msc.send_initial_dp(/*service_key=*/10, supi.substr(5));
    const auto answer = msc.reply();
    ASSERT_TRUE(answer.has_value());
    EXPECT_TRUE(answer->ended);
    EXPECT_TRUE(answer->released);
    EXPECT_TRUE(bill(supi, 1).at("appliedCustomerBillingRate").empty());
}

// ADR-0895: the CHF makes a CDR of every one-time event (TS 32.256 5.2.3.2.2), of one that asks for
// no units too. It costs nothing, and a repeated request makes no second one.
TEST_F(ReleaseCdrAmount, ARegistrationHasACdrAndIsNotBilled) {
    const auto supi = subscriber("99976");
    const json event{
        {"nfConsumerIdentification", {{"nodeFunctionality", "AMF"}}},
        {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
        {"invocationSequenceNumber", 1},
        {"subscriberIdentifier", supi},
        {"oneTimeEvent", true},
        {"oneTimeEventType", "PEC"},
        {"registrationChargingInformation", {{"registrationMessagetype", "INITIAL"}}}};
    for (const std::string key : {"registration-" + supi, "registration-" + supi}) {
        const auto answer = post(kCharging, event, {}, key);
        ASSERT_TRUE(answer.has_value());
        EXPECT_EQ(answer->status, 201) << answer->body;
    }
    const auto run = bill(supi, 1);
    EXPECT_EQ(run.at("cdrsExamined"), 1);
    EXPECT_TRUE(run.at("appliedCustomerBillingRate").empty());
}

// ADR-0919: a visitor's session is recorded by QoS flow and not billed here. Its home network
// charges it.
TEST_F(ReleaseCdrAmount, AVisitorsSessionIsRecordedAndNotBilled) {
    const auto supi = subscriber("00102");
    auto request = charging_request(supi, 1, std::nullopt);
    request.erase("multipleUnitUsage");
    request["roamingQBCInformation"] = json::object();
    const auto created = post(kCharging, request);
    ASSERT_TRUE(created.has_value());
    ASSERT_EQ(created->status, 201) << created->body;
    EXPECT_FALSE(json::parse(created->body).contains("multipleUnitInformation"));
    const auto location = created->headers.find("location")->second;
    request["invocationSequenceNumber"] = 2;
    request["roamingQBCInformation"]["multipleQFIcontainer"] =
        json::array({{{"localSequenceNumber", 1}, {"totalVolume", 600'000}},
                     {{"localSequenceNumber", 2}, {"totalVolume", 200'000}}});
    const auto released =
        post(kCharging + location.substr(location.rfind('/')) + "/release", request);
    ASSERT_TRUE(released.has_value());
    EXPECT_EQ(released->status, 204) << released->body;
    const auto run = bill(supi, 1);
    EXPECT_EQ(run.at("cdrsExamined"), 1);
    EXPECT_TRUE(run.at("appliedCustomerBillingRate").empty());
}
