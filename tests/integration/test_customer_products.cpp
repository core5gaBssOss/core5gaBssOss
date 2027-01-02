// ADR-0850: each customer is rated from the products they bought, and a postpaid customer is billed
// without a balance. Real nrf and chf with their CDR store; the product catalogue, the subscriber
// management and the balance management are scripted here. Every price is for 1 MB in rating
// group 10.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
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

// The catalogue lists "catalogue-first" (9 USD) before every other offering, so a CHF that takes
// the first match charges 9.
class Bss {
public:
    Bss() : server_(ioc_, "127.0.0.1", 0, test_tls()) {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        json offerings = json::array();
        json prices = json::array();
        const auto add = [&](const std::string& name, double usd, bool sellable) {
            prices.push_back({{"id", "price-" + name},
                              {"name", name},
                              {"price", {{"value", usd}, {"unit", "USD"}}},
                              {"unitOfMeasure", {{"amount", 1.0}, {"units", "MB"}}},
                              {"prodSpecCharValueUse",
                               json::array({{{"name", "ratingGroup"},
                                             {"productSpecCharacteristicValue",
                                              json::array({{{"value", 10}}})}}})}});
            offerings.push_back(
                {{"id", name},
                 {"name", name},
                 {"isSellable", sellable},
                 {"lifecycleStatus", "Active"},
                 {"productOfferingPrice", json::array({{{"id", "price-" + name}}})}});
        };
        add("catalogue-first", 9.0, true);
        add("consumer", 1.0, true);
        add("enterprise", 2.0, true);
        add("withdrawn", 3.0, false);
        add("standard", 4.0, true);
        add("pass", 0.0, true);
        const auto answer = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route("GET", catalog + "/productOffering", answer(offerings));
        server_.add_route("GET", catalog + "/productOfferingPrice", answer(prices));
        server_.add_route(
            "GET", catalog + "/productOfferingPrice/{id}", [prices](const http2::Request& req) {
                for (const auto& price : prices) {
                    if (price.at("id") == req.path_params.at("id")) {
                        return http2::Response::json(200, price.dump());
                    }
                }
                return http2::Response::json(404, "{}");
            });
        server_.add_route("GET",
                          "/bss-api/subscriberManagement/v1/subscriber/by-supi/{supi}",
                          [this](const http2::Request& req) {
                              const std::lock_guard lock(mutex_);
                              if (down_) {
                                  return http2::Response::json(503, "{}");
                              }
                              const auto it = customers_.find(req.path_params.at("supi"));
                              return it == customers_.end()
                                         ? http2::Response::json(404, "{}")
                                         : http2::Response::json(200, it->second.dump());
                          });
        server_.add_route("GET",
                          "/bss-api/subscriberManagement/v1/productCharge",
                          [this](const http2::Request& req) {
                              const std::lock_guard lock(mutex_);
                              if (down_) {
                                  return http2::Response::json(503, "{}");
                              }
                              auto out = json::array();
                              for (const auto& one : charges_) {
                                  if (one.at("supi") == req.query_params.find("supi")->second) {
                                      out.push_back(one);
                                  }
                              }
                              return http2::Response::json(200, out.dump());
                          });
        server_.add_route("GET", prepay + "/bucket", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            if (balance_down_) {
                return http2::Response::json(503, "{}");
            }
            const auto who = req.query_params.find("relatedParty.id");
            return who != req.query_params.end() && who->second == in_purse_
                       ? http2::Response::json(200, R"([{"id": "trip-purse"}])")
                       : http2::Response::json(200, "[]");
        });
        server_.add_route("POST", "/internal-balance/v1/payers", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            json out = json::object();
            for (const auto& ref : json::parse(req.body)) {
                if (const auto it = payers_.find(ref.get<std::string>()); it != payers_.end()) {
                    out[it->first] = it->second;
                }
            }
            return http2::Response::json(200, out.dump());
        });
        for (const char* action : {"/reserveBalance", "/adjustBalance"}) {
            server_.add_route("POST", prepay + action, [this](const http2::Request& req) {
                {
                    const std::lock_guard lock(mutex_);
                    ++balance_calls_;
                    if (const auto ref = req.headers.find("x-chf-charging-data-ref");
                        ref != req.headers.end()) {
                        payers_[ref->second] = "trip-purse";
                    }
                }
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

    void customer(const std::string& supi,
                  const std::string& mode,
                  const std::vector<std::string>& offerings) {
        json products = json::array();
        for (const auto& id : offerings) {
            products.push_back({{"productOfferingId", id}});
        }
        const std::lock_guard lock(mutex_);
        customers_[supi] = {
            {"supi", supi}, {"chargingMode", mode}, {"productSubscriptions", products}};
    }
    // ADR-0986: a product bought for a time, in front of the customer's own.
    void buys(const std::string& supi, const std::string& offering, std::chrono::seconds left) {
        const std::lock_guard lock(mutex_);
        auto& products = customers_.at(supi)["productSubscriptions"];
        products.insert(
            products.begin(),
            json{{"productOfferingId", offering},
                 {"endDate", sbi_core::format_rfc3339(std::chrono::system_clock::now() + left)}});
        charges_.push_back({{"id", "ps-" + supi},
                            {"supi", supi},
                            {"productOfferingId", offering},
                            {"name", "Day pass"},
                            {"date", "2027-01-01T00:00:00Z"},
                            {"oneTimePrice", {{"value", 1.5}, {"unit", "USD"}}}});
    }
    void purse_member(const std::string& supi) { // ADR-1071
        const std::lock_guard lock(mutex_);
        in_purse_ = supi;
    }
    void balance_management_down(bool down) {
        const std::lock_guard lock(mutex_);
        balance_down_ = down;
    }
    void customer_status(const std::string& supi, const std::string& status) {
        const std::lock_guard lock(mutex_);
        customers_.at(supi)["status"] = status;
    }
    void subscriber_management_down(bool down) {
        const std::lock_guard lock(mutex_);
        down_ = down;
    }
    int balance_calls() {
        const std::lock_guard lock(mutex_);
        return balance_calls_;
    }

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::map<std::string, json> customers_;
    json charges_ = json::array();
    bool down_ = false;
    bool balance_down_ = false;
    std::string in_purse_;
    std::map<std::string, std::string> payers_;
    int balance_calls_ = 0;
};

class CustomerProducts : public ::testing::Test {
protected:
    void SetUp() override { start({"standard"}); }

    void start(const std::vector<std::string>& default_offerings, int cache_seconds = 0) {
        chf_.reset();
        nrf_.reset();
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nf_test::register_test_af(); // each test has a new NRF
        ::setenv("CHF_PRODUCT_CATALOG_BASE", bss_.base().c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss_.base().c_str(), 1);
        ::setenv("CHF_SUBSCRIBER_MANAGEMENT_BASE", bss_.base().c_str(), 1);
        std::ifstream in(CHF_CONFIG_TEMPLATE);
        auto cfg = json::parse(in);
        cfg["customer_products"] = {{"enabled", true},
                                    {"default_offering_ids", default_offerings},
                                    {"cache_seconds", cache_seconds}};
        const auto path = std::string(::testing::TempDir()) + "customer_products_chf.json";
        std::ofstream(path) << cfg.dump(2);
        ::setenv("CHF_CONFIG_FILE", path.c_str(), 1);
        chf_.emplace(CHF_PATH);
        ::unsetenv("CHF_CONFIG_FILE");
        ::unsetenv("CHF_SUBSCRIBER_MANAGEMENT_BASE");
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

    std::optional<http2::ClientResponse>
    post(const std::string& url, const json& body, const std::string& token = {}) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace("content-type", "application/json");
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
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
                {"multipleUnitUsage", json::array({usage})}};
    }

    // Starts a session; false when no units were granted.
    bool open(const std::string& supi, std::string& ref) {
        const auto created = post(kCharging, charging_request(supi, 1, std::nullopt));
        if (!created || created->status != 201) {
            ADD_FAILURE() << "Create: " << (created ? created->body : "no answer");
            return false;
        }
        const auto location = created->headers.find("location");
        if (location == created->headers.end()) {
            ADD_FAILURE() << "Create without a Location";
            return false;
        }
        ref = location->second.substr(location->second.rfind('/') + 1);
        const json info = json::parse(created->body).at("multipleUnitInformation").at(0);
        result_code_ = info.value("resultCode", "");
        return info.contains("grantedUnit") && info.at("grantedUnit").contains("totalVolume");
    }

    // The answer for the rating group of a later request of the session.
    json go_on(const std::string& supi, const std::string& ref, int sequence, int used) {
        const auto updated =
            post(kCharging + "/" + ref + "/update", charging_request(supi, sequence, used));
        if (!updated || updated->status != 200) {
            ADD_FAILURE() << "Update: " << (updated ? updated->body : "no answer");
            return json::object();
        }
        return json::parse(updated->body).at("multipleUnitInformation").at(0);
    }

    void close(const std::string& supi, const std::string& ref) {
        const auto released =
            post(kCharging + "/" + ref + "/release", charging_request(supi, 2, 1'000'000));
        ASSERT_TRUE(released.has_value());
        ASSERT_EQ(released->status, 204) << released->body;
    }

    // What a session of 1 MB costs this customer.
    double cost_of_1_mb(const std::string& supi) {
        std::string ref;
        EXPECT_TRUE(open(supi, ref)) << "nothing granted to " << supi;
        close(supi, ref);
        const auto items = bill(supi, 1).at("appliedCustomerBillingRate");
        EXPECT_EQ(items.size(), 1U);
        return items.empty() ? 0.0 : items.at(0).at("taxExcludedAmount").at("value").get<double>();
    }

    // The subscriber's bill, once the CDR store holds `cdrs` of their final records.
    json bill(const std::string& supi, std::size_t cdrs) {
        json out;
        EXPECT_TRUE(nf_test::wait_until_ready(
            [&] {
                const auto r = post(kChf + "/internal-billing/v1/runs",
                                    {{"billingAccountId", "acc-0850"},
                                     {"billNo", "bill-0850"},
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

    Bss bss_;
    std::string result_code_; // of the last session opened

    http2::Client client_{test_tls()};
    sbi_core::OAuth2Client billing_tokens_{nf_test::test_af_client(),
                                           std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                           nf_test::kTestAfInstanceId,
                                           "internal-billing",
                                           "CHF"};

private:
    std::optional<nf_test::SpawnedProcess> nrf_, chf_;
};

std::string subscriber(const char* prefix) {
    const auto run = std::to_string(::getpid());
    return std::string("imsi-") + prefix + std::string(10 - run.size(), '0') + run;
}

} // namespace

TEST_F(CustomerProducts, EachCustomerPaysThePriceOfTheirOwnProduct) {
    const auto consumer = subscriber("99981");
    const auto enterprise = subscriber("99982");
    bss_.customer(consumer, "PREPAID", {"consumer"});
    bss_.customer(enterprise, "PREPAID", {"enterprise"});
    EXPECT_NEAR(cost_of_1_mb(consumer), 1.0, 1e-6);
    EXPECT_NEAR(cost_of_1_mb(enterprise), 2.0, 1e-6);
}

TEST_F(CustomerProducts, AProductNoLongerSoldStillRatesItsCustomers) {
    const auto supi = subscriber("99983");
    bss_.customer(supi, "PREPAID", {"withdrawn"});
    EXPECT_NEAR(cost_of_1_mb(supi), 3.0, 1e-6);
}

TEST_F(CustomerProducts, WithoutAProductTheDefaultOfferingAppliesNotTheFirstInTheCatalogue) {
    const auto without = subscriber("99984");
    bss_.customer(without, "PREPAID", {});
    EXPECT_NEAR(cost_of_1_mb(without), 4.0, 1e-6);
    EXPECT_NEAR(cost_of_1_mb(subscriber("99985")), 4.0, 1e-6) << "a customer nobody knows";
}

TEST_F(CustomerProducts, WithoutAProductAndADefaultNothingIsGranted) {
    start({});
    const auto supi = subscriber("99986");
    bss_.customer(supi, "PREPAID", {});
    std::string ref;
    EXPECT_FALSE(open(supi, ref));
}

TEST_F(CustomerProducts, APostpaidCustomerIsBilledAndNoBalanceIsTouched) {
    const auto supi = subscriber("99987");
    bss_.customer(supi, "POSTPAID", {"enterprise"});
    EXPECT_NEAR(cost_of_1_mb(supi), 2.0, 1e-6);
    EXPECT_EQ(bss_.balance_calls(), 0);
}

// ADR-1071: nothing would stop them at the end of the purse otherwise, and the bill would ask for
// it.
TEST_F(CustomerProducts, APurseAlsoPaysForAPostpaidMember) {
    const auto supi = subscriber("99986");
    bss_.customer(supi, "POSTPAID", {"enterprise"});
    bss_.purse_member(supi);
    std::string ref;
    ASSERT_TRUE(open(supi, ref));
    EXPECT_EQ(bss_.balance_calls(), 1) << "nothing was held in the purse";
    bss_.purse_member(""); // the session goes on as it began
    close(supi, ref);
    EXPECT_EQ(bss_.balance_calls(), 3) << "the purse did not pay";
    ASSERT_TRUE(open(supi, ref));
    close(supi, ref);
    const auto items = bill(supi, 2).at("appliedCustomerBillingRate");
    ASSERT_EQ(items.size(), 1U) << "the bill asks for what the purse paid: " << items.dump();
    EXPECT_TRUE(items.at(0).at("id").get<std::string>().starts_with(ref)) << items.dump();
    EXPECT_EQ(bss_.balance_calls(), 3) << "outside of the purse the bill pays";
    bss_.balance_management_down(true);
    EXPECT_FALSE(open(supi, ref)) << "it is not known who pays";
    bss_.balance_management_down(false);
    EXPECT_TRUE(open(supi, ref));
}

TEST_F(CustomerProducts, ASessionIsSettledInThePaymentModeItStartedIn) {
    const auto supi = subscriber("99988");
    bss_.customer(supi, "PREPAID", {"consumer"});
    std::string ref;
    ASSERT_TRUE(open(supi, ref));
    ASSERT_EQ(bss_.balance_calls(), 1);
    bss_.customer(supi, "POSTPAID", {"consumer"});
    close(supi, ref);
    EXPECT_EQ(bss_.balance_calls(), 3) << "the reservation was not returned and debited";
}

TEST_F(CustomerProducts, WhenTheLookupFailsKnownCustomersKeepTheirPriceAndOthersGetNothing) {
    const auto known = subscriber("99989");
    const auto unseen = subscriber("99990");
    bss_.customer(known, "PREPAID", {"consumer"});
    bss_.customer(unseen, "PREPAID", {"consumer"});
    std::string ref;
    ASSERT_TRUE(open(known, ref));
    close(known, ref);
    bss_.subscriber_management_down(true);
    EXPECT_TRUE(open(known, ref));
    EXPECT_FALSE(open(unseen, ref));
}

// ADR-0876. The cache is on, as in operation: an order counts for the next session, not a minute
// later.
TEST_F(CustomerProducts, ASuspendedOrEndedCustomerGetsNothingFromTheNextSessionOn) {
    start({"standard"}, 60);
    const auto supi = subscriber("99991");
    bss_.customer(supi, "PREPAID", {"consumer"});
    std::string running;
    ASSERT_TRUE(open(supi, running));
    for (const char* status : {"suspended", "terminated"}) {
        bss_.customer_status(supi, status);
        std::string ref;
        EXPECT_FALSE(open(supi, ref)) << status;
        EXPECT_EQ(result_code_, "END_USER_SERVICE_DENIED") << status;
    }
    const auto calls = bss_.balance_calls();
    close(supi, running);
    EXPECT_GT(bss_.balance_calls(), calls) << "what was used before is still paid";
    bss_.customer_status(supi, "active");
    std::string ref;
    EXPECT_TRUE(open(supi, ref));
}

TEST_F(CustomerProducts, AChangedProductPricesTheNextSession) {
    start({"standard"}, 60);
    const auto supi = subscriber("99992");
    bss_.customer(supi, "PREPAID", {"consumer"});
    EXPECT_NEAR(cost_of_1_mb(supi), 1.0, 1e-6);
    bss_.customer(supi, "PREPAID", {"enterprise"});
    std::string ref;
    ASSERT_TRUE(open(supi, ref));
    close(supi, ref);
    double total = 0;
    for (const auto& line : bill(supi, 2).at("appliedCustomerBillingRate")) {
        total += line.at("taxExcludedAmount").at("value").get<double>();
    }
    EXPECT_NEAR(total, 3.0, 1e-6);
}

// ADR-0986. The customer's own product costs 1 USD for each MB, the pass 1.50 USD once.
TEST_F(CustomerProducts, APassIsPaidOnceAndItsSessionDoesNotOutliveIt) {
    const auto supi = subscriber("99979");
    bss_.customer(supi, "POSTPAID", {"consumer"});
    bss_.buys(supi, "pass", 6s);
    std::string during;
    ASSERT_TRUE(open(supi, during));
    const auto more = go_on(supi, during, 2, 500'000);
    ASSERT_TRUE(more.contains("grantedUnit"));
    ASSERT_TRUE(more.contains("validityTime"));
    EXPECT_LE(more.at("validityTime").get<int>(), 6);

    std::this_thread::sleep_for(7s);
    const auto after = go_on(supi, during, 3, 900'000);
    EXPECT_FALSE(after.contains("grantedUnit")) << after.dump();
    EXPECT_EQ(after.value("resultCode", ""), "END_USER_SERVICE_DENIED");
    ASSERT_EQ(
        post(kCharging + "/" + during + "/release", charging_request(supi, 4, 900'000))->status,
        204);

    // The next session has the customer's own price; the bill has both, the pass once.
    std::string next;
    ASSERT_TRUE(open(supi, next));
    close(supi, next);
    double pass = 0.0, data = 0.0;
    const auto items = bill(supi, 2).at("appliedCustomerBillingRate");
    for (const auto& item : items) {
        (item.at("name") == "Day pass" ? pass : data) +=
            item.at("taxExcludedAmount").at("value").get<double>();
    }
    EXPECT_NEAR(pass, 1.5, 1e-9);
    EXPECT_NEAR(data, 1.0, 1e-6);

    bss_.subscriber_management_down(true);
    const auto without = post(kChf + "/internal-billing/v1/runs",
                              {{"billingAccountId", "acc-0850"},
                               {"billNo", "bill-0986"},
                               {"subscriberIdentifier", supi},
                               {"periodStart", "2020-01-01 00:00:00"},
                               {"periodEnd", "2100-01-01 00:00:00"}},
                              billing_tokens_.get_bearer_token().value_or(""));
    ASSERT_TRUE(without.has_value());
    EXPECT_EQ(without->status, 503) << "a bill that leaves the pass out";
}
