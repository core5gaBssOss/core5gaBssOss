// ADR-0888: two CHFs on one Valkey. The first one is killed in the middle of a request, at the
// moment when the balance system has done its part and the CHF has not heard of it. The client,
// which is what the SMF uses, goes on at the second one. The money is held once and charged once.
//
// Real: the NRF and both CHFs. Scripted here: the product catalogue and the balance system, which
// answers a repeated request as the real one does (ADR-0862). 1.00 EUR buys 1,000,000 octets.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kFirst = "https://127.0.0.1:7784";
constexpr const char* kSecond = "https://127.0.0.1:7984";
constexpr const char* kCharging = "/nchf-convergedcharging/v3/chargingdata";

http2::TlsConfig tls_of(const char* nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Bss {
public:
    Bss() : server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        const json price{
            {"id", "price-data"},
            {"name", "Data"},
            {"price", {{"value", 1.0}, {"unit", "EUR"}}},
            {"unitOfMeasure", {{"amount", 1.0}, {"units", "MB"}}},
            {"prodSpecCharValueUse",
             json::array({{{"name", "ratingGroup"},
                           {"productSpecCharacteristicValue", json::array({{{"value", 1}}})}}})}};
        const json offering{{"id", "offering-data"},
                            {"name", "Data"},
                            {"isSellable", true},
                            {"lifecycleStatus", "Active"},
                            {"productOfferingPrice", json::array({{{"id", "price-data"}}})}};
        const auto ok = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route("GET", catalog + "/productOffering", ok(json::array({offering})));
        server_.add_route("GET", catalog + "/productOfferingPrice", ok(json::array({price})));
        server_.add_route("GET", catalog + "/productOfferingPrice/{id}", ok(price));
        server_.add_route("GET", prepay + "/bucket", ok(json::array()));
        server_.add_route("POST", prepay + "/reserveBalance", [this](const http2::Request& req) {
            return once(req, [this](double amount) {
                held_ += amount;
                amount > 0 ? ++reservations : ++returns;
            });
        });
        server_.add_route("POST", prepay + "/adjustBalance", [this](const http2::Request& req) {
            return once(req, [this](double amount) {
                spent_ -= amount;
                ++debits;
            });
        });
        server_.start();
        for (int i = 0; i < 4; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Bss() {
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    Bss(const Bss&) = delete;
    Bss& operator=(const Bss&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    double held() {
        const std::lock_guard lock(mutex_);
        return held_;
    }
    double spent() {
        const std::lock_guard lock(mutex_);
        return spent_;
    }
    // Runs once, after the balance did the n-th request from now and before it answers.
    void after_request(int n, std::function<void()> event) {
        const std::lock_guard lock(mutex_);
        until_event_ = n;
        event_ = std::move(event);
    }

    std::atomic<int> reservations{0}, returns{0}, debits{0};

private:
    http2::Response once(const http2::Request& req, const std::function<void(double)>& book) {
        auto body = json::parse(req.body);
        const auto key = req.headers.find("idempotency-key");
        std::function<void()> event;
        http2::Response resp;
        {
            const std::lock_guard lock(mutex_);
            if (key != req.headers.end()) {
                if (const auto it = answered_.find(key->second); it != answered_.end()) {
                    return it->second;
                }
            }
            book(body.at("amount").at("amount").get<double>());
            body["id"] = "x";
            body["status"] = "completed";
            resp = http2::Response::json(201, body.dump());
            if (key != req.headers.end()) {
                answered_.emplace(key->second, resp);
            }
            if (until_event_ > 0 && --until_event_ == 0) {
                event = std::move(event_);
            }
        }
        if (event) {
            event();
        }
        return resp;
    }

    std::mutex mutex_;
    double held_ = 0.0, spent_ = 0.0;
    int until_event_ = 0;
    std::function<void()> event_;
    std::map<std::string, http2::Response> answered_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::vector<std::thread> threads_;
};

class ChfFailover : public ::testing::Test {
protected:
    void SetUp() override {
        // What a CHF that a test before killed was at: the CHFs of this one would settle it.
        const char* store = std::getenv("CHF_REDIS_URL");
        sw::redis::Redis(store != nullptr ? store : "tcp://127.0.0.1:6379")
            .del("chf:settlement:open");
        // Read once by the client of this process; every test is a process of its own (ctest).
        ::setenv(
            "SBI_ALTERNATIVES",
            json::array(
                {{{"api_root", kFirst}, {"alternatives", {kSecond}}, {"answer_timeout_ms", 4000}}})
                .dump()
                .c_str(),
            1);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        start(first_, 0);
        start(second_, 200);
        nf_test::attach_test_tokens(client);
        for (const auto* chf : {kFirst, kSecond}) {
            // Straight to each: the path is not there, so nothing is charged.
            http2::Client direct(tls_of("hello-nf"));
            ASSERT_TRUE(nf_test::wait_until_ready(
                [&] {
                    http2::ClientRequest req;
                    req.method = "GET";
                    req.url = std::string(chf) + "/none";
                    req.resolve = {"none.invalid:1:127.0.0.1"}; // takes no alternative
                    const auto r = direct.send(req);
                    return r && r->status == 404;
                },
                20s))
                << chf;
        }
        // Until the CHFs have the catalogue and their tokens: one session of its own.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto ref = create();
                return ref && release(*ref, 2, 0) == 204 && bss.reservations > 0;
            },
            30s));
        reservations_ = bss.reservations;
        debits_ = bss.debits;
        ASSERT_NEAR(bss.held(), 0.0, 1e-6);
        ASSERT_NEAR(bss.spent(), 0.0, 1e-6);
    }
    void start(std::optional<nf_test::SpawnedProcess>& chf, int ports_up) {
        std::ifstream in(CHF_CONFIG_TEMPLATE);
        auto cfg = json::parse(in);
        cfg["port"] = 7784 + ports_up;
        cfg["metrics_bind_address"] = "127.0.0.1:" + std::to_string(9472 + ports_up);
        cfg["diameter_port"] = 3868 + ports_up;
        cfg["cap_port"] = 2905 + ports_up;
        cfg["product_catalog_base_url"] = bss.base();
        cfg["balance_management_base_url"] = bss.base();
        cfg["idempotency_claim_seconds"] = 3;
        cfg["settlement_retry_seconds"] = 1;
        const auto path =
            ::testing::TempDir() + "chf_failover_" + std::to_string(ports_up) + ".json";
        std::ofstream(path) << cfg.dump(1);
        ::setenv("CHF_CONFIG_FILE", path.c_str(), 1);
        chf.emplace(CHF_PATH);
        ::unsetenv("CHF_CONFIG_FILE");
        nf_test::wait_tcp_listening(static_cast<std::uint16_t>(7784 + ports_up));
    }
    void kill_first_after(int requests_of_the_balance) {
        bss.after_request(requests_of_the_balance, [this] {
            ::kill(first_->pid(), SIGKILL);
            first_->wait_for_exit();
            killed = true;
        });
    }

    // What the SMF does: one key for the request, however often it is sent (send_to_chf).
    std::optional<http2::ClientResponse> send(const std::string& path, const json& body) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(kFirst) + kCharging + path;
        req.headers.emplace("content-type", "application/json");
        req.headers.emplace(std::string(sbi_core::headers::kRequestInfo),
                            "idempotency-key=" + sbi_core::generate_uuid_v4());
        req.body = body.dump();
        for (int i = 0; i < 15; ++i) {
            const auto r = client.send(req);
            if (!r) {
                return std::nullopt;
            }
            if (r->status != 503) {
                return *r;
            }
            std::this_thread::sleep_for(500ms);
        }
        return std::nullopt;
    }
    static json request(int invocation, std::optional<long> used) {
        json usage{{"ratingGroup", 1}};
        if (used) {
            usage["usedUnitContainer"] =
                json::array({{{"localSequenceNumber", invocation}, {"totalVolume", *used}}});
        }
        return {{"nfConsumerIdentification", {{"nodeFunctionality", "SMF"}}},
                {"invocationTimeStamp", "2026-12-24T12:00:00Z"},
                {"invocationSequenceNumber", invocation},
                {"subscriberIdentifier", "imsi-999700000008880"},
                {"multipleUnitUsage", json::array({usage})}};
    }
    static long granted(const http2::ClientResponse& r) {
        return json::parse(r.body)
            .at("multipleUnitInformation")
            .at(0)
            .at("grantedUnit")
            .at("totalVolume")
            .get<long>();
    }
    std::optional<std::string> create() {
        const auto r = send("", request(1, std::nullopt));
        if (!r || r->status != 201 || !json::parse(r->body).contains("multipleUnitInformation") ||
            granted(*r) != 1'000'000) {
            return std::nullopt;
        }
        const auto location = r->headers.find("location")->second;
        return location.substr(location.rfind('/') + 1);
    }
    long release(const std::string& ref, int invocation, long used) {
        const auto r = send("/" + ref + "/release", request(invocation, used));
        return r ? r->status : 0;
    }

    Bss bss;
    http2::Client client{tls_of("hello-nf")};
    int reservations_ = 0, debits_ = 0;
    std::atomic<bool> killed{false};
    std::optional<nf_test::SpawnedProcess> nrf_, first_, second_;
};

} // namespace

TEST_F(ChfFailover, ACreateIsDoneOnceAndTheSessionGoesOnAtTheOther) {
    kill_first_after(1);
    const auto ref = create();
    ASSERT_TRUE(ref);
    EXPECT_TRUE(killed);
    EXPECT_EQ(bss.reservations, reservations_ + 1);
    EXPECT_NEAR(bss.held(), 1.0, 1e-6);
    EXPECT_EQ(release(*ref, 2, 500'000), 204);
    EXPECT_NEAR(bss.held(), 0.0, 1e-6);
    EXPECT_NEAR(bss.spent(), 0.5, 1e-6);
}

TEST_F(ChfFailover, AnUpdateReservesOnce) {
    const auto ref = create();
    ASSERT_TRUE(ref);
    kill_first_after(1);
    const auto r = send("/" + *ref + "/update", request(2, 900'000));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status, 200);
    EXPECT_EQ(granted(*r), 1'000'000);
    EXPECT_TRUE(killed);
    EXPECT_EQ(bss.reservations, reservations_ + 2);
    EXPECT_NEAR(bss.held(), 2.0, 1e-6);
    EXPECT_EQ(release(*ref, 3, 1'500'000), 204);
    EXPECT_NEAR(bss.held(), 0.0, 1e-6);
    EXPECT_NEAR(bss.spent(), 1.5, 1e-6);
}

// The balance has given back what was held, and the debit is open.
TEST_F(ChfFailover, AReleaseThatDiesBeforeTheDebitChargesOnce) {
    const auto ref = create();
    ASSERT_TRUE(ref);
    kill_first_after(1);
    EXPECT_EQ(release(*ref, 2, 250'000), 204);
    EXPECT_TRUE(killed);
    std::this_thread::sleep_for(2500ms); // the settlement's repetitions
    EXPECT_NEAR(bss.held(), 0.0, 1e-6);
    EXPECT_NEAR(bss.spent(), 0.25, 1e-6);
    EXPECT_EQ(bss.debits, debits_ + 1);
}

TEST_F(ChfFailover, AReleaseThatDiesAfterTheDebitChargesOnce) {
    const auto ref = create();
    ASSERT_TRUE(ref);
    kill_first_after(2);
    EXPECT_EQ(release(*ref, 2, 250'000), 204);
    EXPECT_TRUE(killed);
    std::this_thread::sleep_for(2500ms);
    EXPECT_NEAR(bss.held(), 0.0, 1e-6);
    EXPECT_NEAR(bss.spent(), 0.25, 1e-6);
    EXPECT_EQ(bss.debits, debits_ + 1);
}

// A host that is gone does not refuse: the first CHF is stopped, not killed, and goes on later.
TEST_F(ChfFailover, ACreateOfAChfThatHangsAndComesBackIsDoneOnce) {
    bss.after_request(1, [this] { ::kill(first_->pid(), SIGSTOP); });
    const auto ref = create();
    ::kill(first_->pid(), SIGCONT);
    ASSERT_TRUE(ref);
    std::this_thread::sleep_for(2s);
    EXPECT_EQ(bss.reservations, reservations_ + 1);
    EXPECT_NEAR(bss.held(), 1.0, 1e-6);
    EXPECT_EQ(release(*ref, 2, 500'000), 204);
    EXPECT_NEAR(bss.held(), 0.0, 1e-6);
    EXPECT_NEAR(bss.spent(), 0.5, 1e-6);
}
