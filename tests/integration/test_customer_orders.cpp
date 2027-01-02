// ADR-0876: the orders of a customer's life -- activate, change the product, suspend, resume, end
// -- against the real order store, both databases, the real UDR and the real UDM. What the phone
// and its sessions do on such an order is in scripts/test/lifecycle-in-containers.sh.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "provisioning_store.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "udr_adapter.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using provisioning::ProvisionResult;
namespace http2 = sbi_core::http2;

http2::TlsConfig tls(const std::string& identity) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + identity + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + identity + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

std::string env_or(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : fallback;
}

// The consumer of a Nudm_SDM subscription: keeps what the UDM sends.
class Consumer {
public:
    Consumer() : server_(ioc_, "127.0.0.1", 0, tls("hello-nf")) {
        server_.add_route("POST", "/changed", [this](const http2::Request& req) {
            {
                const std::lock_guard lock(mutex_);
                received_.push_back(json::parse(req.body, nullptr, false));
            }
            arrived_.notify_all();
            return http2::Response{.status = 204, .headers = {}, .body = {}};
        });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Consumer() {
        ioc_.stop();
        thread_.join();
    }
    Consumer(const Consumer&) = delete;
    Consumer& operator=(const Consumer&) = delete;
    std::string uri() const {
        return "https://127.0.0.1:" + std::to_string(server_.local_port()) + "/changed";
    }
    json wait(std::size_t count) {
        std::unique_lock lock(mutex_);
        arrived_.wait_for(lock, 20s, [&] { return received_.size() >= count; });
        return received_.size() >= count ? received_[count - 1] : json();
    }

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<json> received_;
};

class CustomerOrders : public ::testing::Test {
protected:
    void SetUp() override {
        // spdlog comes from vcpkg without -fsanitize=thread, so TSan does not see that its registry
        // is made once. Make it before the store's threads log (the program does it in main()).
        spdlog::default_logger();
        try {
            pqxx::connection c(charging_);
            pqxx::work t(c);
            for (const char* id : {"po-0876-a", "po-0876-b"}) {
                t.exec("INSERT INTO product_catalog.product_offering (id, name) VALUES ($1, $1) ON "
                       "CONFLICT (id) DO NOTHING",
                       pqxx::params{id});
            }
            t.commit();
        } catch (const pqxx::broken_connection&) {
            GTEST_SKIP() << "no PostgreSQL at " << charging_ << " (CI has one)";
        }
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        udr_.emplace(UDR_PATH);
        nf_test::wait_tcp_listening(7781);
        // The PostgreSQL of a test has 100 connections.
        ::setenv("PRODUCT_CATALOG_DB_POOL_SIZE", "2", 1);
        ::setenv("BALANCE_MANAGEMENT_DB_POOL_SIZE", "8", 1);
        start_catalogue();
        start_customers();
        start_balances();
    }
    // The owners of the data, the real ones (ADR-1084), on the database of this test.
    void start_customers() {
        ::setenv("SUBSCRIBER_MANAGEMENT_DATABASE_URL", charging_.c_str(), 1);
        customers_.emplace(SUBSCRIBER_MANAGEMENT_PATH);
        nf_test::wait_tcp_listening(7787);
    }
    void start_balances() {
        ::setenv("BALANCE_MANAGEMENT_DATABASE_URL", charging_.c_str(), 1);
        balances_.emplace(BALANCE_MANAGEMENT_PATH);
        nf_test::wait_tcp_listening(7786);
    }
    // The real one (ADR-1082), on the database of this test.
    void start_catalogue() {
        ::setenv("PRODUCT_CATALOG_DATABASE_URL", charging_.c_str(), 1);
        offers_.emplace(PRODUCT_CATALOG_PATH);
        ::unsetenv("PRODUCT_CATALOG_DATABASE_URL");
        nf_test::wait_tcp_listening(7785);
    }

    static std::string supi() {
        static int n = 0;
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        return "imsi-99971" + std::to_string(ms % 1'000'000'00LL * 100 + (n++ % 100));
    }

    ProvisionResult activate(const std::string& supi, const std::string& key) {
        return store_.create_customer_order(
            {{"supi", supi},
             {"idempotencyKey", key},
             {"productOfferingId", "po-0876-a"},
             {"individual", {{"givenName", "Test"}, {"familyName", "Customer"}}},
             {"sim",
              {{"k", "0f1e2d3c4b5a69788796a5b4c3d2e1f0"},
               {"opc", "a0b1c2d3e4f5061728394a5b6c7d8e9f"}}},
             {"initialBalance", {{"unit", "EUR"}, {"amount", 10}}}});
    }
    ProvisionResult change(const std::string& supi,
                           const std::string& key,
                           const std::string& action,
                           const std::string& offering = {}) {
        json body{{"supi", supi}, {"idempotencyKey", key}, {"action", action}};
        if (!offering.empty()) {
            body["productOfferingId"] = offering;
        }
        return store_.change_customer(body);
    }

    // One value of the charging database, for this customer ($1 is the subscriber's id).
    std::string stored(const std::string& query, const std::string& supi) const {
        pqxx::connection c(charging_);
        pqxx::nontransaction t(c);
        const auto rows = t.exec(query, pqxx::params{"sub-" + supi.substr(5)});
        return rows.empty() ? "<none>" : rows[0][0].as<std::string>("<null>");
    }
    std::string products(const std::string& supi) const { // the active ones
        return stored("SELECT string_agg(product_offering_id, ',') FROM "
                      "subscriber_mgmt.product_subscription WHERE subscriber_id = $1 AND status = "
                      "'active'",
                      supi);
    }
    std::string history(const std::string& supi) const {
        return stored("SELECT string_agg(to_status, ',' ORDER BY id) FROM "
                      "subscriber_mgmt.subscriber_lifecycle_event WHERE subscriber_id = $1",
                      supi);
    }

    std::optional<http2::ClientResponse> call(const std::string& method,
                                              const std::string& url,
                                              const std::string& scope,
                                              const std::string& target,
                                              const json& body = nullptr) {
        http2::ClientRequest token;
        token.method = "POST";
        token.url = "https://127.0.0.1:7777/oauth2/token";
        token.headers.emplace("content-type", "application/x-www-form-urlencoded");
        token.body = "grant_type=client_credentials&nfInstanceId=" +
                     std::string(nf_test::kTestAfInstanceId) + "&scope=" + scope +
                     "&targetNfType=" + target;
        const auto granted = nf_test::send_token_request(token);
        if (!granted || granted->status != 200) {
            ADD_FAILURE() << "no token for " << scope;
            return std::nullopt;
        }
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.emplace("authorization",
                            "Bearer " +
                                json::parse(granted->body).at("access_token").get<std::string>());
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        return resp ? std::optional(*resp) : std::nullopt;
    }
    long udr_status(const std::string& path) {
        const auto r =
            call("GET", "https://127.0.0.1:7781/nudr-dr/v2" + path, "nudr-dr", "UDR", nullptr);
        return r ? static_cast<long>(r->status) : 0;
    }

    std::string charging_ = env_or("TEST_SUBSCRIBER_MANAGEMENT_POSTGRES_URL",
                                   "postgresql://postgres@127.0.0.1:5434/charging");
    std::string orchestration_ = env_or("PROVISIONING_ORCHESTRATION_DATABASE_URL",
                                        "postgresql://postgres@127.0.0.1:5434/orchestration");
    provisioning::UdrAdapter adapter_{
        provisioning::parse_udr_adapter_config(json{
            {"udr_base_url", "https://127.0.0.1:7781"},
            {"serving_plmn_id", "99970"},
            {"authentication",
             {{"method", "5G_AKA"}, {"management_field", "8000"}, {"initial_sqn", "000000000000"}}},
            {"network_profiles",
             {{"default",
               {{"snssais", json::array({{{"sst", 1}, {"sd", "000001"}}})},
                {"dnn", "internet"},
                {"ue_ambr", {{"uplink", "1 Gbps"}, {"downlink", "1 Gbps"}}}}},
              {"rfs-speed-steps",
               {{"snssais", json::array({{{"sst", 1}, {"sd", "000001"}}})},
                {"dnn", "internet"},
                {"policy_counter", "speed-limit"},
                {"ue_ambr", {{"uplink", "1 Gbps"}, {"downlink", "1 Gbps"}}}}}}}}),
        tls("provisioning")};
    http2::Client catalog_client_{tls("provisioning")};
    // What a request of provisioning to an owner becomes: a test can lose the answer.
    std::function<bool(const http2::ClientRequest&)> lose_answer_;
    provisioning::Owners owners_{[this](const http2::ClientRequest& req) {
                                     auto answer = catalog_client_.send(req);
                                     if (lose_answer_ && lose_answer_(req)) {
                                         answer = tl::unexpected(std::string("lost by the test"));
                                     }
                                     return answer;
                                 },
                                 "https://127.0.0.1:7787",
                                 "https://127.0.0.1:7786"};
    provisioning::ProductCatalog catalog_{
        [this](const auto& req) { return catalog_client_.send(req); },
        "https://127.0.0.1:7785",
        0s};
    provisioning::ProvisioningStore store_{orchestration_, 4, adapter_, catalog_, owners_};
    http2::Client client_{tls("hello-nf")};
    std::optional<nf_test::SpawnedProcess> nrf_, udr_, offers_, customers_, balances_;
};

} // namespace

TEST_F(CustomerOrders, EveryOrderCountsOnceAndOnlyWhereItFits) {
    const auto who = supi();
    const auto key = [&](const char* n) { return who + "." + n; };
    EXPECT_EQ(change(who, key("0"), "suspend").status, "notFound");
    ASSERT_EQ(activate(who, key("1")).status, "completed");
    EXPECT_EQ(activate(who, key("1")).status, "completed") << "the same order again";
    EXPECT_EQ(activate(who, key("1b")).status, "conflict") << "the customer exists";

    EXPECT_EQ(change(who, key("2"), "modify", "po-0876-a").status, "conflict")
        << "the same product";
    EXPECT_EQ(change(who, key("2"), "modify", "po-0876-b").status, "completed");
    EXPECT_EQ(products(who), "po-0876-b");
    EXPECT_EQ(change(who, key("3"), "modify", "po-0876-a").status, "completed");
    EXPECT_EQ(change(who, key("2"), "modify", "po-0876-b").status, "completed");
    EXPECT_EQ(products(who), "po-0876-a") << "an old order, sent again, undid a newer one";
    EXPECT_EQ(change(who, key("2"), "suspend").status, "conflict") << "the key of another order";

    EXPECT_EQ(change(who, key("4"), "resume").status, "conflict") << "is not suspended";
    EXPECT_EQ(change(who, key("4"), "suspend").status, "completed");
    EXPECT_EQ(change(who, key("5"), "suspend").status, "conflict");
    EXPECT_EQ(change(who, key("6"), "modify", "po-0876-b").status, "completed");
    EXPECT_EQ(history(who), "active,active,active,suspended,suspended") << "still suspended";
    EXPECT_EQ(change(who, key("7"), "resume").status, "completed");

    EXPECT_EQ(change(who, key("8"), "terminate").status, "completed");
    EXPECT_EQ(products(who), "<null>");
    EXPECT_EQ(udr_status("/subscription-data/" + who +
                         "/authentication-data/authentication-subscription"),
              404)
        << "the SIM keys are still there";
    EXPECT_EQ(change(who, key("8"), "terminate").status, "completed");
    EXPECT_EQ(change(who, key("9"), "resume").status, "conflict");
    EXPECT_EQ(activate(who, key("1")).status, "conflict") << "the first order brings nobody back";
    EXPECT_EQ(activate(who, key("10")).status, "completed");
    EXPECT_EQ(products(who), "po-0876-a");
    EXPECT_EQ(udr_status("/subscription-data/" + who +
                         "/authentication-data/authentication-subscription"),
              200);
    EXPECT_EQ(stored("SELECT remaining_value_amount::int FROM balance_mgmt.bucket WHERE 'sub-' || "
                     "substr(id, 6) = $1",
                     who),
              "20");
}

// ADR-0988: the catalogue says which network profile a product has; no setting names the offering.
TEST_F(CustomerOrders, AnOfferingNamesItsNetworkProfile) {
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        for (const auto& [id, candidate] : std::map<std::string, std::string>{
                 {"po-0988-steps", "rfs-speed-steps"}, {"po-0988-other", "no-such-profile"}}) {
            t.exec("INSERT INTO product_catalog.product_offering (id, name, service_candidate_id) "
                   "VALUES ($1, $1, $2) ON CONFLICT (id) DO NOTHING",
                   pqxx::params{id, candidate});
        }
        t.commit();
    }
    const auto who = supi();
    const auto has_steps = [&](const std::string& who) {
        const auto r = call("GET",
                            "https://127.0.0.1:7781/nudr-dr/v2/policy-data/ues/" + who + "/sm-data",
                            "nudr-dr",
                            "UDR");
        EXPECT_TRUE(r && r->status == 200);
        return r && r->body.find("speed-limit") != std::string::npos;
    };
    ASSERT_EQ(activate(who, who + ".1").status, "completed"); // names none: the default
    EXPECT_FALSE(has_steps(who));
    EXPECT_EQ(change(who, who + ".2", "modify", "po-0988-steps").status, "completed");
    EXPECT_TRUE(has_steps(who));
    EXPECT_EQ(change(who, who + ".3", "suspend").status, "completed");
    EXPECT_EQ(change(who, who + ".4", "resume").status, "completed");
    EXPECT_TRUE(has_steps(who)) << "lost by a suspension";
    EXPECT_EQ(change(who, who + ".5", "modify", "po-0988-other").status, "completed");
    EXPECT_FALSE(has_steps(who));

    const auto fresh = supi(); // from the first order
    EXPECT_EQ(store_
                  .create_customer_order(
                      {{"supi", fresh},
                       {"idempotencyKey", fresh + ".1"},
                       {"productOfferingId", "po-0988-steps"},
                       {"individual", {{"givenName", "Test"}, {"familyName", "Customer"}}},
                       {"sim",
                        {{"k", "0f1e2d3c4b5a69788796a5b4c3d2e1f0"},
                         {"opc", "a0b1c2d3e4f5061728394a5b6c7d8e9f"}}}})
                  .status,
              "completed");
    EXPECT_TRUE(has_steps(fresh));
}

TEST_F(CustomerOrders, WhatIsNotAnOrderIsRejected) {
    const auto who = supi();
    ASSERT_EQ(activate(who, who + ".1").status, "completed");
    EXPECT_EQ(change("999", who + ".2", "suspend").status, "rejected");
    EXPECT_EQ(change(who, "", "suspend").status, "rejected");
    EXPECT_EQ(change(who, who + ".2", "pause").status, "rejected");
    EXPECT_EQ(change(who, who + ".2", "modify").status, "rejected");
    EXPECT_EQ(change(who, who + ".2", "suspend", "po-0876-b").status, "rejected");
    EXPECT_EQ(change(who, who + ".2", "modify", "no-such-offering").status, "failed");
    EXPECT_EQ(products(who), "po-0876-a");
    EXPECT_EQ(history(who), "active");
}

TEST_F(CustomerOrders, OrdersAtTheSameTimeAreDoneOneAfterTheOther) {
    const auto who = supi();
    ASSERT_EQ(activate(who, who + ".1").status, "completed");
    std::vector<std::future<ProvisionResult>> same, different;
    for (int i = 0; i < 8; ++i) {
        same.push_back(std::async(std::launch::async,
                                  [&] { return change(who, who + ".2", "modify", "po-0876-b"); }));
    }
    for (auto& order : same) {
        EXPECT_EQ(order.get().status, "completed");
    }
    EXPECT_EQ(history(who), "active,active");
    for (int i = 0; i < 8; ++i) {
        different.push_back(std::async(std::launch::async, [&, i] {
            return change(who, who + ".s" + std::to_string(i), "suspend");
        }));
    }
    int completed = 0;
    for (auto& order : different) {
        const auto status = order.get().status;
        completed += status == "completed" ? 1 : 0;
        EXPECT_TRUE(status == "completed" || status == "conflict") << status;
    }
    EXPECT_EQ(completed, 1);
    EXPECT_EQ(history(who), "active,active,suspended");
}

TEST_F(CustomerOrders, AFailedOrderIsFinishedLaterUnlessANewerOneCameFirst) {
    const auto who = supi();
    ASSERT_EQ(activate(who, who + ".1").status, "completed");
    udr_.reset();
    const auto failed = change(who, who + ".2", "suspend");
    EXPECT_EQ(failed.status, "failed");
    ASSERT_EQ(failed.tasks.size(), 2U);
    EXPECT_EQ(failed.tasks[0]["status"], "done");
    EXPECT_EQ(failed.tasks[1]["status"], "failed");
    udr_.emplace(UDR_PATH);
    nf_test::wait_tcp_listening(7781);
    EXPECT_EQ(change(who, who + ".2", "suspend").status, "completed");
    EXPECT_EQ(history(who), "active,suspended");

    udr_.reset();
    EXPECT_EQ(change(who, who + ".3", "modify", "po-0876-b").status, "failed");
    udr_.emplace(UDR_PATH);
    nf_test::wait_tcp_listening(7781);
    EXPECT_EQ(change(who, who + ".4", "resume").status, "completed");
    EXPECT_EQ(change(who, who + ".3", "modify", "po-0876-b").status, "conflict");
    EXPECT_EQ(change(who, who + ".3", "modify", "po-0876-b").status, "conflict");
    EXPECT_EQ(history(who), "active,suspended,suspended,active");
}

TEST_F(CustomerOrders, TheUdmTellsItsSubscriberAboutEachOrder) {
    const auto who = supi();
    ASSERT_EQ(activate(who, who + ".1").status, "completed");
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::wait_tcp_listening(7780);
    std::this_thread::sleep_for(3s); // the UDM's own subscription at the UDR
    Consumer consumer;
    const std::string sdm = "https://127.0.0.1:7780/nudm-sdm/v2/";
    const auto subscribed =
        call("POST",
             sdm + who + "/sdm-subscriptions",
             "nudm-sdm",
             "UDM",
             {{"nfInstanceId", nf_test::kTestAfInstanceId},
              {"callbackReference", consumer.uri()},
              {"monitoredResourceUris", json::array({sdm + who + "/sm-data"})}});
    ASSERT_TRUE(subscribed.has_value());
    ASSERT_EQ(subscribed->status, 201) << subscribed->body;

    const auto packet_services = [&]() -> std::string {
        const auto r = call("GET", sdm + who + "/sm-data", "nudm-sdm", "UDM");
        if (!r || r->status != 200) {
            return r ? std::to_string(r->status) : "no answer";
        }
        return json::parse(r->body).at(0).value("odbPacketServices", "allowed");
    };
    EXPECT_EQ(packet_services(), "allowed");
    ASSERT_EQ(change(who, who + ".2", "suspend").status, "completed");
    const auto first = consumer.wait(1);
    ASSERT_TRUE(first.is_object()) << "the UDM sent nothing";
    EXPECT_TRUE(first.contains("notifyItems")) << first.dump();
    EXPECT_EQ(packet_services(), "ALL_PACKET_SERVICES");
    ASSERT_EQ(change(who, who + ".3", "resume").status, "completed");
    ASSERT_TRUE(consumer.wait(2).is_object());
    EXPECT_EQ(packet_services(), "allowed");
    ASSERT_EQ(change(who, who + ".4", "terminate").status, "completed");
    ASSERT_TRUE(consumer.wait(3).is_object());
    EXPECT_EQ(packet_services(), "404");
}

// ADR-0986: a product for a time, next to the customer's own. po-0986-pass costs 4 EUR for a day.
TEST_F(CustomerOrders, AProductIsBoughtForATimePaidOnceAndEndsByItself) {
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec("INSERT INTO product_catalog.product_offering (id, name, lifecycle_status, "
               "is_sellable) VALUES ('po-0986-pass', 'Day pass', 'Active', true) ON CONFLICT DO "
               "NOTHING");
        t.exec("INSERT INTO product_catalog.product_offering_price (id, price_type, price_unit, "
               "price_value) VALUES ('pr-0986', 'oneTime', 'EUR', 4) ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.offering_price_ref (offering_id, price_id) VALUES "
               "('po-0986-pass', 'pr-0986') ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.offering_term (id, offering_id, duration_amount, "
               "duration_units) VALUES ('t-0986', 'po-0986-pass', 1, 'day') ON CONFLICT DO "
               "NOTHING");
        t.commit();
    }
    const auto who = supi();
    const auto balance = [&] {
        return stored("SELECT remaining_value_amount::float8::text FROM balance_mgmt.bucket WHERE "
                      "'sub-' || substr(id, 6) = $1",
                      who);
    };
    ASSERT_EQ(activate(who, who + ".1").status, "completed"); // with 10 EUR
    EXPECT_EQ(change(who, who + ".2", "buy").status, "rejected") << "which product?";
    EXPECT_EQ(change(who, who + ".2", "buy", "po-0876-b").status, "rejected") << "has no term";

    std::vector<std::future<ProvisionResult>> same;
    for (int i = 0; i < 6; ++i) {
        same.push_back(std::async(std::launch::async,
                                  [&] { return change(who, who + ".2", "buy", "po-0986-pass"); }));
    }
    for (auto& order : same) {
        EXPECT_EQ(order.get().status, "completed");
    }
    EXPECT_EQ(balance(), "6") << "one order is paid once";
    EXPECT_EQ(stored("SELECT (end_date - start_date)::text || ' ' || "
                     "(characteristics->'oneTimePrice'->>'value') FROM "
                     "subscriber_mgmt.product_subscription WHERE subscriber_id = $1 AND "
                     "product_offering_id = 'po-0986-pass'",
                     who),
              "1 day 4");
    EXPECT_EQ(change(who, who + ".3", "modify", "po-0876-b").status, "completed");
    EXPECT_NE(products(who).find("po-0986-pass"), std::string::npos) << "a modify took the pass";
    EXPECT_EQ(change(who, who + ".4", "buy", "po-0986-pass").status, "completed") << "a second one";
    EXPECT_EQ(balance(), "2");
    EXPECT_EQ(change(who, who + ".5", "buy", "po-0986-pass").status, "conflict") << "2 EUR left";
    EXPECT_EQ(balance(), "2");

    const auto ended = [&] {
        return stored("SELECT count(*)::text FROM subscriber_mgmt.product_subscription WHERE "
                      "subscriber_id = $1 AND status = 'expired'",
                      who);
    };
    store_.end_expired_products();
    EXPECT_EQ(ended(), "0");
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec("UPDATE subscriber_mgmt.product_subscription SET end_date = now() - interval '1 "
               "second' WHERE subscriber_id = $1 AND end_date IS NOT NULL AND status = 'active'",
               pqxx::params{"sub-" + who.substr(5)});
        t.commit();
    }
    udr_.reset();
    store_.end_expired_products();
    EXPECT_EQ(ended(), "0") << "nobody told the network";
    udr_.emplace(UDR_PATH);
    nf_test::wait_tcp_listening(7781);
    EXPECT_GE(store_.end_expired_products(), 2U);
    EXPECT_EQ(ended(), "2");
    EXPECT_EQ(products(who), "po-0876-b");
    EXPECT_EQ(balance(), "2");
}

// ADR-1072: at the start of a month many packages end at the same moment.
TEST_F(CustomerOrders, PackagesThatEndTogetherAreRenewedBeforeTheNetworkIsTold) {
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec("INSERT INTO product_catalog.product_offering (id, name, lifecycle_status, "
               "is_sellable) VALUES ('po-1072-pack', 'Package', 'Active', true) ON CONFLICT (id) "
               "DO UPDATE SET lifecycle_status = 'Active', is_sellable = true");
        t.exec("INSERT INTO product_catalog.product_offering_price (id, price_type, price_unit, "
               "price_value) VALUES ('pr-1072', 'oneTime', 'EUR', 4) ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.offering_price_ref (offering_id, price_id) VALUES "
               "('po-1072-pack', 'pr-1072') ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.offering_term (id, offering_id, duration_amount, "
               "duration_units) VALUES ('t-1072', 'po-1072-pack', 1, 'day') ON CONFLICT DO "
               "NOTHING");
        t.commit();
    }
    std::vector<std::string> customers;
    const int count = std::stoi(env_or("TEST_RENEWALS", "12")); // more, to measure
    for (int i = 0; i < count; ++i) {
        customers.push_back(supi());
        const auto& who = customers.back();
        ASSERT_EQ(activate(who, who + ".1").status, "completed"); // with 10 EUR
        ASSERT_EQ(store_
                      .change_customer({{"supi", who},
                                        {"idempotencyKey", who + ".2"},
                                        {"action", "buy"},
                                        {"productOfferingId", "po-1072-pack"},
                                        {"renew", true}})
                      .status,
                  "completed");
    }
    const auto all_end_now = [&] {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        for (const auto& who : customers) {
            t.exec("UPDATE subscriber_mgmt.product_subscription SET end_date = now() - interval "
                   "'1 second' WHERE subscriber_id = $1 AND end_date IS NOT NULL AND status = "
                   "'active'",
                   pqxx::params{"sub-" + who.substr(5)});
        }
        t.commit();
    };
    const auto each_has = [&](const std::string& packages, const std::string& money) {
        for (const auto& who : customers) {
            EXPECT_EQ(stored("SELECT count(*) FILTER (WHERE status = 'active' AND end_date > "
                             "now()) || ' of ' || count(*) FROM subscriber_mgmt."
                             "product_subscription WHERE subscriber_id = $1 AND "
                             "product_offering_id = 'po-1072-pack'",
                             who),
                      packages);
            EXPECT_EQ(stored("SELECT remaining_value_amount::float8::text FROM "
                             "balance_mgmt.bucket WHERE 'sub-' || substr(id, 6) = $1",
                             who),
                      money);
        }
    };
    each_has("1 of 1", "6");

    all_end_now();
    udr_.reset();
    const auto begin = std::chrono::steady_clock::now();
    store_.end_expired_products();
    std::cout << count << " renewals took "
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count()
              << " s\n";
    each_has("1 of 2", "2"); // paid once, and there although the UDR does not answer
    store_.end_expired_products();
    each_has("1 of 2", "2");

    udr_.emplace(UDR_PATH);
    nf_test::wait_tcp_listening(7781);
    provisioning::ProvisioningStore restarted{orchestration_, 4, adapter_, catalog_, owners_};
    std::size_t told = 0;
    while (const auto steps = restarted.end_expired_products()) {
        told += steps;
    }
    EXPECT_GE(told, customers.size()) << "the UDR is told later";
    for (const auto& who : customers) {
        EXPECT_EQ(stored("SELECT count(*) FROM subscriber_mgmt.product_subscription WHERE "
                         "subscriber_id = $1 AND characteristics ? 'networkToTell'",
                         who),
                  "0");
    }
    each_has("1 of 2", "2");

    all_end_now(); // 2 EUR do not pay for a third one
    while (store_.end_expired_products() > 0) {
    }
    each_has("0 of 2", "2");
}

// ADR-1072: only a customer who cannot pay loses the renewal, not one whose turn the database
// missed.
TEST_F(CustomerOrders, ARenewalThatTheDatabaseMissedIsTriedAgain) {
    const auto who = supi();
    ASSERT_EQ(activate(who, who + ".1").status, "completed");
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec("INSERT INTO product_catalog.product_offering (id, name, lifecycle_status, "
               "is_sellable) VALUES ('po-1072-free', 'Package', 'Active', true) ON CONFLICT (id) "
               "DO UPDATE SET lifecycle_status = 'Active', is_sellable = true");
        t.exec("INSERT INTO product_catalog.offering_term (id, offering_id, duration_amount, "
               "duration_units) VALUES ('t-1072-free', 'po-1072-free', 1, 'day') ON CONFLICT DO "
               "NOTHING");
        t.commit();
    }
    ASSERT_EQ(store_
                  .change_customer({{"supi", who},
                                    {"idempotencyKey", who + ".2"},
                                    {"action", "buy"},
                                    {"productOfferingId", "po-1072-free"},
                                    {"renew", true}})
                  .status,
              "completed");
    const auto packages = [&] {
        return stored("SELECT count(*) FILTER (WHERE status = 'active' AND end_date > now()) || "
                      "' of ' || count(*) FROM subscriber_mgmt.product_subscription WHERE "
                      "subscriber_id = $1 AND product_offering_id = 'po-1072-free'",
                      who);
    };
    pqxx::connection c(charging_);
    {
        pqxx::work t(c);
        t.exec("UPDATE subscriber_mgmt.product_subscription SET end_date = now() - interval '1 "
               "second' WHERE subscriber_id = $1 AND end_date IS NOT NULL",
               pqxx::params{"sub-" + who.substr(5)});
        t.commit();
    }
    {
        pqxx::work busy(c);
        busy.exec("SELECT 1 FROM balance_mgmt.bucket WHERE 'sub-' || substr(id, 6) = $1 FOR UPDATE",
                  pqxx::params{"sub-" + who.substr(5)});
        store_.end_expired_products(); // the balance management gives up after 5 s
        EXPECT_EQ(packages(), "0 of 1");
    }
    store_.end_expired_products(); // the balance management gives up after 5 s
    EXPECT_EQ(packages(), "1 of 2");
}

// ADR-1082: a catalogue that is silent says nothing about a product. Nothing is sold at a guess,
// and no customer loses a package by it.
TEST_F(CustomerOrders, ASilentCatalogueDelaysAnOrderAndLosesNoRenewal) {
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec("INSERT INTO product_catalog.product_offering (id, name, lifecycle_status, "
               "is_sellable) VALUES ('po-1082', 'Day pass', 'Active', true) ON CONFLICT (id) DO "
               "NOTHING");
        t.exec("INSERT INTO product_catalog.product_offering_price (id, price_type, price_unit, "
               "price_value) VALUES ('pp-1082', 'oneTime', 'EUR', 2.5) ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.offering_price_ref (offering_id, price_id) VALUES "
               "('po-1082', 'pp-1082') ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.offering_term (id, offering_id, duration_amount, "
               "duration_units) VALUES ('t-1082', 'po-1082', 1, 'day') ON CONFLICT DO NOTHING");
        t.commit();
    }
    const auto who = supi();
    const auto balance = [&] {
        return stored("SELECT trim_scale(remaining_value_amount) FROM balance_mgmt.bucket WHERE "
                      "'sub-' || substr(id, 6) = $1",
                      who);
    };
    const auto passes = [&] {
        return stored("SELECT count(*) FILTER (WHERE status = 'active' AND end_date > now()) || "
                      "' of ' || count(*) FROM subscriber_mgmt.product_subscription WHERE "
                      "subscriber_id = $1 AND product_offering_id = 'po-1082'",
                      who);
    };
    const auto buy = [&] {
        return store_
            .change_customer({{"supi", who},
                              {"idempotencyKey", who + ".2"},
                              {"action", "buy"},
                              {"productOfferingId", "po-1082"},
                              {"renew", true}})
            .status;
    };

    offers_.reset();
    EXPECT_EQ(activate(who, who + ".1").status, "failed");
    start_catalogue();
    EXPECT_EQ(activate(who, who + ".1").status, "completed") << "the same order goes on";
    EXPECT_EQ(balance(), "10");

    offers_.reset();
    EXPECT_EQ(buy(), "unavailable");
    EXPECT_EQ(passes(), "0 of 0");
    EXPECT_EQ(balance(), "10");
    EXPECT_FALSE(store_.get_order("ord-" + who + ".2").has_value()) << "it was written down";
    EXPECT_EQ(change(who, who + ".3", "suspend").status, "completed")
        << "the network profile is known";
    EXPECT_EQ(change(who, who + ".4", "resume").status, "completed");
    start_catalogue();
    EXPECT_EQ(buy(), "completed");
    EXPECT_EQ(buy(), "completed") << "the same order again";
    EXPECT_EQ(passes(), "1 of 1");
    EXPECT_EQ(balance(), "7.5");

    offers_.reset();
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec("UPDATE subscriber_mgmt.product_subscription SET end_date = now() - interval '2 "
               "days' WHERE subscriber_id = $1 AND end_date IS NOT NULL",
               pqxx::params{"sub-" + who.substr(5)});
        t.commit();
    }
    store_.end_expired_products();
    EXPECT_EQ(passes(), "0 of 1");
    EXPECT_EQ(balance(), "7.5");
    start_catalogue();
    store_.end_expired_products();
    EXPECT_EQ(passes(), "1 of 2") << "the renewal was given up";
    EXPECT_EQ(balance(), "5");
    EXPECT_EQ(store_.included(who).size(), 0U);
}

TEST(ProductOfTheCatalogue, IsSoldForATimeOnlyWithOneTermAndOneCurrency) {
    const json offering{
        {"id", "po"},
        {"name", "Pass"},
        {"lifecycleStatus", "Active"},
        {"isSellable", true},
        {"serviceCandidate", {{"id", "rfs"}}},
        {"productOfferingTerm", json::array({{{"duration", {{"amount", 2}, {"units", "Hour"}}}}})}};
    const auto price = [](double value, const char* unit, json included = nullptr) {
        json out{
            {"id", "pp"}, {"priceType", "oneTime"}, {"price", {{"value", value}, {"unit", unit}}}};
        if (!included.is_null()) {
            out["prodSpecCharValueUse"] = json::array(
                {{{"name", "included"},
                  {"productSpecCharacteristicValue", json::array({{{"value", included}}})}}});
        }
        return out.get<bss_sid::ProductOfferingPrice>();
    };
    const auto read = [](const json& offering, const auto&... prices) {
        return provisioning::read_product(offering.get<bss_sid::ProductOffering>(), {prices...});
    };
    const auto one = read(offering, price(0.1, "EUR"), price(0.2, "EUR"));
    ASSERT_TRUE(one.timed.has_value());
    EXPECT_EQ(one.name, "Pass");
    EXPECT_EQ(one.service_candidate, "rfs");
    EXPECT_EQ(one.timed->price, "0.3");
    EXPECT_EQ(one.timed->unit, "EUR");
    EXPECT_EQ(one.timed->amount, 2);
    EXPECT_EQ(one.timed->duration, "hours");
    EXPECT_EQ(read(offering, price(100, "EUR")).timed->price, "100");
    EXPECT_EQ(read(offering).timed->price, "0");
    EXPECT_FALSE(read(offering, price(1, "EUR"), price(1, "USD")).timed.has_value());
    for (const auto& change : {json{{"isSellable", false}},
                               json{{"isSellable", nullptr}},
                               json{{"lifecycleStatus", "Retired"}},
                               json{{"productOfferingTerm", json::array()}}}) {
        auto other = offering;
        other.merge_patch(change);
        EXPECT_FALSE(read(other).timed.has_value()) << change;
    }

    const json ten{{"name", "data"}, {"amount", 10}, {"unit", "GB"}};
    auto eleven = ten;
    eleven["amount"] = 11;
    const auto with = read(offering, price(1, "EUR", ten), price(1, "EUR", ten));
    EXPECT_TRUE(with.included_error.empty());
    EXPECT_EQ(with.included.at("data").amount, 10e9);
    EXPECT_FALSE(
        read(offering, price(1, "EUR", ten), price(1, "EUR", eleven)).included_error.empty());
    EXPECT_FALSE(read(offering, price(1, "EUR", json{{"amount", 1}})).included_error.empty());
}

TEST(ProductOfTheCatalogue, IsAskedOncePerTimeAndByItsWholeId) {
    std::vector<std::string> asked;
    long status = 200;
    provisioning::ProductCatalog catalog(
        [&](const http2::ClientRequest& req) -> tl::expected<http2::ClientResponse, std::string> {
            asked.push_back(req.url);
            return http2::ClientResponse{.status = status,
                                         .headers = {},
                                         .body = R"({"id":"a","name":"A"})",
                                         .tls_exports = {}};
        },
        "https://catalogue",
        60s);
    ASSERT_NE(catalog.product("a/../b?c"), nullptr);
    EXPECT_EQ(catalog.product("a/../b?c")->name, "A");
    ASSERT_EQ(asked.size(), 1U);
    EXPECT_EQ(asked[0],
              "https://catalogue/tmf-api/productCatalogManagement/v4/productOffering/"
              "a%2F..%2Fb%3Fc");
    EXPECT_EQ(catalog.product(""), nullptr);
    EXPECT_EQ(asked.size(), 1U);
    status = 404;
    EXPECT_EQ(catalog.product("gone"), nullptr);
    status = 500;
    EXPECT_THROW(catalog.product("other"), provisioning::Unavailable);
    const auto before = asked.size();
    EXPECT_THROW(catalog.product("third"), provisioning::Unavailable);
    EXPECT_EQ(asked.size(), before) << "a silent catalogue is asked by everyone";
}

// ADR-1084: customer and balance are changed by two programs. Whatever is lost in between, the
// money and the product go together.
TEST_F(CustomerOrders, AnOrderThatBreaksOffLeavesMoneyAndProductTogether) {
    {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec("INSERT INTO product_catalog.product_offering (id, name, lifecycle_status, "
               "is_sellable) VALUES ('po-1084', 'Shared day', 'Active', true) ON CONFLICT DO "
               "NOTHING");
        t.exec("INSERT INTO product_catalog.product_offering_price (id, price_type, price_unit, "
               "price_value) VALUES ('pp-1084', 'oneTime', 'EUR', 3) ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.offering_price_ref (offering_id, price_id) VALUES "
               "('po-1084', 'pp-1084') ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.prod_spec_char_value_use (id, price_id, name) VALUES "
               "('u-1084', 'pp-1084', 'included') ON CONFLICT DO NOTHING");
        t.exec("INSERT INTO product_catalog.char_value_specification (char_value_use_id, value) "
               "SELECT 'u-1084', '{\"name\":\"data\",\"amount\":5,\"unit\":\"GB\"}' WHERE NOT "
               "EXISTS (SELECT 1 FROM product_catalog.char_value_specification WHERE "
               "char_value_use_id = 'u-1084')");
        t.exec("INSERT INTO product_catalog.offering_term (id, offering_id, duration_amount, "
               "duration_units) VALUES ('t-1084', 'po-1084', 1, 'day') ON CONFLICT DO NOTHING");
        t.commit();
    }
    const auto ends_with = [](const std::string& path) {
        return [path](const http2::ClientRequest& req) { return req.url.ends_with(path); };
    };
    const auto who = supi();
    const auto has = [&] { // money, active products of the kind, balances for what they include
        return stored("SELECT (SELECT trim_scale(remaining_value_amount) FROM balance_mgmt.bucket "
                      "WHERE id = 'imsi-' || substr($1, 5)) || ' EUR, ' || (SELECT count(*) FROM "
                      "subscriber_mgmt.product_subscription WHERE subscriber_id = $1 AND status = "
                      "'active' AND product_offering_id = 'po-1084') || ' products, ' || (SELECT "
                      "count(*) FROM balance_mgmt.bucket WHERE id LIKE 'inc-ps-ord-imsi-' || "
                      "substr($1, 5) || '.%')",
                      who);
    };
    const auto buy = [&](const std::string& key, json members = json::array()) {
        json order{{"supi", who},
                   {"idempotencyKey", who + "." + key},
                   {"action", "buy"},
                   {"productOfferingId", "po-1084"}};
        if (!members.empty()) {
            order["members"] = members;
        }
        return store_.change_customer(order).status;
    };

    // The activation: the answer of each owner is lost once, and the opening amount counts once.
    lose_answer_ = ends_with("/order");
    EXPECT_EQ(activate(who, who + ".1").status, "failed");
    lose_answer_ = ends_with("/opening");
    EXPECT_EQ(activate(who, who + ".1").status, "failed");
    lose_answer_ = nullptr;
    EXPECT_EQ(activate(who, who + ".1").status, "completed");
    EXPECT_EQ(has(), "10 EUR, 0 products, 0");

    // Paid, but the customer does not hear of it: the same order goes on.
    lose_answer_ = ends_with("/purchase");
    EXPECT_THROW(buy("2"), provisioning::Unavailable) << "not even checked";
    int asked = 0;
    lose_answer_ = [&](const auto& req) { return req.url.ends_with("/purchase") && ++asked == 2; };
    EXPECT_EQ(buy("2"), "failed");
    EXPECT_EQ(has(), "7 EUR, 0 products, 1");
    lose_answer_ = nullptr;
    EXPECT_EQ(buy("2"), "completed");
    EXPECT_EQ(buy("2"), "completed");
    EXPECT_EQ(has(), "7 EUR, 1 products, 1");

    // Nobody sends it again: the money comes back by itself, and the order can still be sent.
    asked = 0;
    lose_answer_ = [&](const auto& req) { return req.url.ends_with("/purchase") && ++asked == 2; };
    EXPECT_EQ(buy("3"), "failed");
    lose_answer_ = nullptr;
    EXPECT_EQ(store_.settle_purchases(1h), 0U) << "it is still young";
    EXPECT_EQ(has(), "4 EUR, 1 products, 2");
    EXPECT_GE(store_.settle_purchases(0s), 1U);
    EXPECT_EQ(has(), "7 EUR, 1 products, 1");
    EXPECT_EQ(buy("3"), "completed");
    EXPECT_EQ(has(), "4 EUR, 2 products, 2");

    // The customer has the product and only the answer is lost: nothing goes back.
    lose_answer_ = ends_with("/order");
    EXPECT_EQ(buy("4"), "failed");
    lose_answer_ = nullptr;
    EXPECT_EQ(store_.settle_purchases(0s), 0U);
    EXPECT_EQ(has(), "1 EUR, 3 products, 3");
    EXPECT_EQ(buy("4"), "completed");
    EXPECT_EQ(has(), "1 EUR, 3 products, 3");

    // A member who is no customer: the owner of customers refuses, and the money is back at once.
    const auto rich = supi();
    ASSERT_EQ(activate(rich, rich + ".1").status, "completed");
    const auto refused = store_.change_customer({{"supi", rich},
                                                 {"idempotencyKey", rich + ".2"},
                                                 {"action", "buy"},
                                                 {"productOfferingId", "po-1084"},
                                                 {"members", {"imsi-999990000000001"}}});
    EXPECT_EQ(refused.status, "failed");
    EXPECT_EQ(stored("SELECT trim_scale(remaining_value_amount) FROM balance_mgmt.bucket WHERE id "
                     "= 'imsi-' || substr($1, 5)",
                     rich),
              "10");
}
