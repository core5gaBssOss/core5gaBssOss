// ADR-0897: charging of northbound API calls on N44 (TS 32.254 clause 5.4), through the real nrf,
// nef and chf. The AF, the UDM, the product catalogue and the balance management are scripted here;
// the balance keeps what is held and what is spent, so each test ends on the money.
// An API call costs 0.05, and the AF is the customer.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "capif_test_actors.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kNef = "https://127.0.0.1:7790";
constexpr const char* kBdt = "https://127.0.0.1:7790/3gpp-bdt/v1/af-0897/subscriptions";
constexpr const char* kMonitoring =
    "https://127.0.0.1:7790/3gpp-monitoring-event/v1/af-0897/subscriptions";
constexpr const char* kSignedIn = "rid678.tid1@5gc.mnc070.mcc999.3gppnetwork.org";
constexpr double kOneCall = 0.05;

http2::TlsConfig tls_of(const std::string& nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Peers {
public:
    Peers() : server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        const json price{
            {"id", "price-api"},
            {"name", "API calls"},
            {"price", {{"value", 5.0}, {"unit", "EUR"}}},
            {"unitOfMeasure", {{"amount", 100.0}, {"units", "unit"}}},
            {"prodSpecCharValueUse",
             json::array({{{"name", "ratingGroup"},
                           {"productSpecCharacteristicValue", json::array({{{"value", 44}}})}},
                          {{"name", "personSharePercent"},
                           {"productSpecCharacteristicValue", json::array({{{"value", 40}}})}}})}};
        const json offering{{"id", "offering-api"},
                            {"name", "API calls"},
                            {"isSellable", true},
                            {"lifecycleStatus", "Active"},
                            {"productOfferingPrice", json::array({{{"id", "price-api"}}})}};
        const auto ok = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route("GET", catalog + "/productOffering", ok(json::array({offering})));
        server_.add_route("GET", catalog + "/productOfferingPrice", ok(json::array({price})));
        server_.add_route("GET", catalog + "/productOfferingPrice/{id}", ok(price));
        server_.add_route("GET", prepay + "/bucket", [](const http2::Request& req) {
            const auto resource = req.query_params.find("logicalResource.id");
            const bool person =
                resource != req.query_params.end() && resource->second == "msisdn-99970000897";
            return http2::Response::json(
                200, person ? R"([{"id":"person","usageType":"monetary"}])" : "[]");
        });
        server_.add_route("POST", prepay + "/reserveBalance", [this](const http2::Request& req) {
            auto body = json::parse(req.body);
            const double amount = body.at("amount").at("amount").get<double>();
            const std::lock_guard<std::mutex> lock(mutex_);
            if (auto before = answered(req)) {
                return *before;
            }
            const bool covered = amount <= credit - spent_ - held_ + 1e-9;
            held_ += covered ? amount : 0.0;
            customer_ = req.body;
            body["id"] = "r";
            body["status"] = covered ? "completed" : "failed";
            return answer(req, body);
        });
        server_.add_route("POST", prepay + "/adjustBalance", [this](const http2::Request& req) {
            auto body = json::parse(req.body);
            const std::lock_guard<std::mutex> lock(mutex_);
            if (auto before = answered(req)) {
                return *before;
            }
            const auto amount = body.at("amount").at("amount").get<double>();
            if (body.at("bucket").at("id") == "person") { // ADR-1001
                if (share_away > 0) {
                    --share_away;
                    return http2::Response::json(503, "{}");
                }
                person_ += amount;
            } else {
                spent_ -= amount;
            }
            body["id"] = "a";
            body["status"] = "completed";
            return answer(req, body);
        });
        // The AAnF: it knows the phone that signed in with its SIM, and no other.
        server_.add_route(
            "POST", "/naanf-akma/v1/retrieve-applicationkey", [](const http2::Request& req) {
                if (json::parse(req.body).at("aKId") != kSignedIn) {
                    return http2::problem_response(
                        403, "Forbidden", "unknown A-KID", "K_AKMA_NOT_PRESENT");
                }
                return http2::Response::json(
                    200,
                    json{{"expiry", "2099-01-01T00:00:00Z"}, {"kaf", std::string(64, 'a')}}.dump());
            });
        server_.add_route("POST", "/naiotf-aiot/v1/request-inv", [this](const http2::Request& req) {
            const std::lock_guard<std::mutex> lock(mutex_);
            callback_ = json::parse(req.body).at("notifUri").get<std::string>();
            return http2::Response::json(200, R"({"transId":"1"})");
        });
        server_.add_route(
            "POST", "/nudm-ee/v1/{ueIdentity}/ee-subscriptions", [this](const http2::Request& req) {
                const std::lock_guard<std::mutex> lock(mutex_);
                callback_ = json::parse(req.body).at("callbackReference").get<std::string>();
                auto resp = http2::Response::json(201, req.body);
                resp.headers.emplace("location", req.path + "/ee-1");
                return resp;
            });
        server_.add_route("POST", "/af/notify", [this](const http2::Request& req) {
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                const auto it = req.headers.find("location-proof");
                proof_ = it == req.headers.end() ? std::string{} : it->second;
                told_ = json::parse(req.body);
            }
            ++notifications;
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        server_.start();
        for (int i = 0; i < 4; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Peers() {
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    Peers(const Peers&) = delete;
    Peers& operator=(const Peers&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    double spent() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return spent_;
    }
    double held() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return held_;
    }
    double person_got() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return person_;
    }
    // The last notification to the AF, and the record of ADR-1005 that came with it.
    std::pair<json, std::string> told() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return {told_, proof_};
    }
    std::string callback() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return callback_;
    }
    std::string customer() { // the last request to hold money
        const std::lock_guard<std::mutex> lock(mutex_);
        return customer_;
    }

    std::atomic<double> credit{10.0};
    std::atomic<int> notifications{0};
    std::atomic<int> share_away{0}; // so many credits get no answer

private:
    std::mutex mutex_;
    std::string callback_;
    std::string proof_;
    json told_;
    std::string customer_;
    double person_ = 0.0;
    // As the balance management: a repeated Idempotency-Key gets the first answer, nothing moves.
    std::map<std::string, std::string> answers_;
    std::optional<http2::Response> answered(const http2::Request& req) {
        const auto key = req.headers.find("idempotency-key");
        const auto before = key == req.headers.end() ? answers_.end() : answers_.find(key->second);
        if (before == answers_.end()) {
            return std::nullopt;
        }
        auto resp = http2::Response::json(201, before->second);
        resp.headers.emplace("x-idempotent-replay", "true");
        return resp;
    }
    http2::Response answer(const http2::Request& req, const json& body) {
        if (const auto key = req.headers.find("idempotency-key"); key != req.headers.end()) {
            answers_[key->second] = body.dump();
        }
        return http2::Response::json(201, body.dump());
    }
    double held_ = 0.0;
    double spent_ = 0.0;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::vector<std::thread> threads_;
};

class NefCharging : public ::testing::Test {
protected:
    void start(json charging, const json& functions = json::object()) {
        std::ifstream in(NEF_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["udm_base_url"] = peers.base();
        cfg["aanf_base_url"] = peers.base();
        cfg["ambient_iot"]["aiotfs"][0]["base_url"] = peers.base();
        cfg["application_functions"] = functions;
        cfg["capif"].update(capif);
        cfg["signed_location_reports"]["enabled"] = proofs;
        charging["enabled"] = true;
        charging["timeout_ms"] = 3000;
        charging["retry_interval_ms"] = 300;
        for (const auto& [key, value] : charging.items()) {
            cfg["exposure_charging"][key] = value;
        }
        std::ofstream(nef_config) << cfg.dump(2);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        start_chf();
        ::setenv("NEF_CONFIG_FILE", nef_config.c_str(), 1);
        nef_.emplace(NEF_PATH);
        ::unsetenv("NEF_CONFIG_FILE");
        nf_test::attach_test_tokens(client);
        nf_test::wait_tcp_listening(7790);
        // An API that is not charged tells when the NEF has its answers; the CHF's own route too.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto r = send("GET", std::string(kNef) + "/3gpp-pdtq-none/v1");
                const auto chf = send("GET", "https://127.0.0.1:7784/none");
                return r == 404 && chf == 404;
            },
            20s));
        // Both have their tokens once a call is paid; it is not counted.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                return send("GET", kBdt) == 200 &&
                       nf_test::wait_until_ready([this] { return peers.spent() > 0.0; }, 3s);
            },
            30s))
            << "the NEF never charged";
        ASSERT_TRUE(settled());
        spent_at_start = peers.spent();
    }
    void restart_nef(const json& functions) {
        std::ifstream in(nef_config);
        auto cfg = json::parse(in);
        cfg["application_functions"] = functions;
        std::ofstream(nef_config) << cfg.dump(2);
        ::setenv("NEF_CONFIG_FILE", nef_config.c_str(), 1);
        nef_.emplace(NEF_PATH);
        ::unsetenv("NEF_CONFIG_FILE");
        nf_test::wait_tcp_listening(7790);
        ASSERT_TRUE(nf_test::wait_until_ready([this] { return send("GET", kBdt) == 200; }, 30s));
        ASSERT_TRUE(settled());
        spent_at_start = peers.spent();
    }
    void start_chf() {
        ::setenv("CHF_PRODUCT_CATALOG_BASE", peers.base().c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", peers.base().c_str(), 1);
        chf_.emplace(CHF_PATH);
        ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
        ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
        nf_test::wait_tcp_listening(7784);
    }
    // The HTTP status, 0 without an answer; `cause` keeps that of the last refusal.
    int send(const std::string& method, const std::string& url, const json& body = {}) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        if (!resp.has_value()) {
            return 0;
        }
        if (resp->status >= 400) {
            cause = json::parse(resp->body, nullptr, false).value("cause", "");
        }
        return resp->status;
    }
    // Every hold is given back or debited, and the money does not move any more.
    bool settled() {
        double last = -1.0;
        return nf_test::wait_until_ready(
            [&] {
                const auto now = peers.spent();
                const bool still = std::abs(now - last) < 1e-9 && std::abs(peers.held()) < 1e-6;
                last = now;
                std::this_thread::sleep_for(500ms);
                return still;
            },
            15s);
    }
    bool pays(double amount) {
        return nf_test::wait_until_ready(
                   [&] { return std::abs(peers.spent() - spent_at_start - amount) < 1e-6; }, 10s) &&
               settled() && std::abs(peers.spent() - spent_at_start - amount) < 1e-6;
    }
    json monitoring() {
        return {{"notificationDestination", peers.base() + "/af/notify"},
                {"monitoringType", "LOSS_OF_CONNECTIVITY"},
                {"msisdn", "99970000897"},
                {"maximumNumberOfReports", 5}};
    }
    // The UDM reports to the callback it was given.
    int report() {
        return send("POST",
                    peers.callback(),
                    json::array({{{"referenceId", 0},
                                  {"eventType", "LOSS_OF_CONNECTIVITY"},
                                  {"timeStamp", "2026-12-25T18:00:00Z"}}}));
    }

    Peers peers;
    http2::Client client{tls_of("hello-nf")};
    const std::string nef_config = (std::filesystem::temp_directory_path() /
                                    ("nef-charging-" + std::to_string(::getpid()) + ".json"))
                                       .string();
    double spent_at_start = 0.0;
    bool proofs = false;
    std::string cause;
    json capif = json::object(); // over the "capif" setting of the NEF
    std::optional<nf_test::SpawnedProcess> nrf_, chf_, nef_;
};

// TS 32.254 5.4.2.6 and 5.4.2.7.
TEST_F(NefCharging, CallsAndNotificationsAreChargedToTheAfOnceTheyAreDone) {
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "PEC"}, {"rating_group", 44}}));
    EXPECT_EQ(send("GET", kBdt), 200);
    EXPECT_TRUE(pays(kOneCall));
    EXPECT_NE(peers.customer().find("af-0897"), std::string::npos) << peers.customer();
    EXPECT_EQ(send("GET", std::string(kBdt) + "/none"), 404);
    EXPECT_TRUE(pays(kOneCall)) << "a call that failed costs nothing";

    EXPECT_EQ(send("POST", kMonitoring, monitoring()), 201);
    EXPECT_TRUE(pays(2 * kOneCall));
    EXPECT_EQ(report(), 204);
    EXPECT_EQ(peers.notifications, 1);
    EXPECT_TRUE(pays(3 * kOneCall));
}

// "Login that counts": a partner pays when a customer signs in with the SIM (AKMA, TS 33.535 6.3).
TEST_F(NefCharging, APartnerPaysForALoginAndNotForAFailedTry) {
    ASSERT_NO_FATAL_FAILURE(
        start({{"mode", "PEC"}, {"rating_groups", {{"3gpp-akma", 44}, {"3gpp-bdt", 44}}}}));
    const auto sign_in = [&](const char* a_kid) {
        return send("POST",
                    std::string(kNef) + "/3gpp-akma/v1/retrieve",
                    {{"afId", "shop.example.com.0100000001"}, {"aKId", a_kid}, {"anonInd", true}});
    };
    EXPECT_EQ(sign_in("rid678.tid2@5gc.mnc070.mcc999.3gppnetwork.org"), 403);
    EXPECT_TRUE(pays(0.0)) << "a try that failed";
    EXPECT_EQ(sign_in(kSignedIn), 200);
    EXPECT_TRUE(pays(kOneCall));
    EXPECT_NE(peers.customer().find(nf_test::kTestAfInstanceId), std::string::npos)
        << peers.customer();
    EXPECT_EQ(sign_in("rid678.tid2@5gc.mnc070.mcc999.3gppnetwork.org"), 403);
    EXPECT_TRUE(pays(kOneCall));
}

// The public key of a certificate, in a file of its own.
static std::string public_key_of(const std::string& certificate, const std::string& path) {
    const std::unique_ptr<BIO, decltype(&BIO_free)> in(BIO_new_file(certificate.c_str(), "r"),
                                                       BIO_free);
    const std::unique_ptr<X509, decltype(&X509_free)> cert(
        PEM_read_bio_X509(in.get(), nullptr, nullptr, nullptr), X509_free);
    const std::unique_ptr<BIO, decltype(&BIO_free)> out(BIO_new_file(path.c_str(), "w"), BIO_free);
    PEM_write_bio_PUBKEY(out.get(), X509_get0_pubkey(cert.get()));
    return path;
}

// ADR-1005: who has the certificate of the NEF can check later where somebody was.
TEST_F(NefCharging, AReportOfAPlaceComesWithARecordThatOthersCanCheck) {
    proofs = true;
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "PEC"}, {"rating_group", 44}}));
    auto wanted = monitoring();
    wanted["monitoringType"] = "LOCATION_REPORTING";
    ASSERT_EQ(send("POST", kMonitoring, wanted), 201);
    EXPECT_TRUE(pays(kOneCall));
    const json place{
        {"nrLocation",
         {{"tai", {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}}},
          {"ncgi", {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"nrCellId", "000000010"}}}}}};
    ASSERT_EQ(send("POST",
                   peers.callback(),
                   json::array({{{"referenceId", 0},
                                 {"eventType", "LOCATION_REPORTING"},
                                 {"report", {{"location", place}}},
                                 {"timeStamp", "2026-12-30T10:00:00Z"}}})),
              204);
    EXPECT_TRUE(pays(2 * kOneCall)) << "the proof is paid for, as each notification";
    const auto [told, proof] = peers.told();
    ASSERT_FALSE(proof.empty()) << told;

    const auto key = public_key_of(std::string(CERTS_DIR) + "/nef/cert.pem", nef_config + ".pub");
    sbi_core::jwt::Verifier check(key, "nef.operator.test");
    const auto good = check.verify(proof);
    EXPECT_TRUE(good.valid) << good.error;
    EXPECT_EQ(good.audience, "af-0897");
    EXPECT_EQ(good.claims.at("notification"), told);
    EXPECT_TRUE(told.at("monitoringEventReports")[0].contains("locationInfo")) << told;
    auto changed = proof;
    changed[proof.find('.') + 20] = changed[proof.find('.') + 20] == 'A' ? 'B' : 'A';
    EXPECT_FALSE(check.verify(changed).valid);
}

// ADR-1001: the person whom a request is about gets a part of its price, once.
TEST_F(NefCharging, ThePersonARequestIsAboutGetsAShareOfItsPrice) {
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "PEC"}, {"rating_group", 44}}));
    const auto person_gets = [this](double amount) {
        return nf_test::wait_until_ready(
            [&] { return std::abs(peers.person_got() - amount) < 1e-6; }, 20s);
    };
    EXPECT_EQ(send("GET", kBdt), 200);
    EXPECT_TRUE(pays(kOneCall));
    EXPECT_DOUBLE_EQ(peers.person_got(), 0.0) << "a request about nobody";

    EXPECT_EQ(send("POST", kMonitoring, monitoring()), 201);
    EXPECT_TRUE(pays(2 * kOneCall)) << "the partner pays the same";
    EXPECT_TRUE(person_gets(0.4 * kOneCall));

    peers.share_away = 1;
    EXPECT_EQ(send("POST", kMonitoring, monitoring()), 201);
    EXPECT_TRUE(person_gets(2 * 0.4 * kOneCall)) << "a share that was not booked is lost";
    EXPECT_TRUE(pays(3 * kOneCall)) << "the partner paid twice";

    auto stranger = monitoring();
    stranger["msisdn"] = "99970000001";
    EXPECT_EQ(send("POST", kMonitoring, stranger), 201);
    EXPECT_TRUE(pays(4 * kOneCall)) << "a person without a balance here";
    EXPECT_NEAR(peers.person_got(), 2 * 0.4 * kOneCall, 1e-6);
}

// An event the CHF did not take is charged when it is back, once.
TEST_F(NefCharging, ACallWhileTheChfIsDownIsChargedLater) {
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "PEC"}, {"rating_group", 44}}));
    ::kill(chf_->pid(), SIGKILL);
    chf_->wait_for_exit();
    EXPECT_EQ(send("GET", kBdt), 200);
    start_chf();
    EXPECT_TRUE(pays(kOneCall));
}

// TS 32.254 5.4.2.2 and 5.4.2.4: nothing without the CHF's grant.
TEST_F(NefCharging, AnAfWithoutCreditIsRefused) {
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "IEC"}, {"rating_group", 44}}));
    EXPECT_EQ(send("POST", kMonitoring, monitoring()), 201);
    EXPECT_TRUE(pays(kOneCall));
    EXPECT_EQ(report(), 204);
    EXPECT_EQ(peers.notifications, 1);
    EXPECT_TRUE(pays(2 * kOneCall));

    peers.credit = peers.spent() + kOneCall / 2;
    EXPECT_EQ(send("GET", kBdt), 403);
    EXPECT_EQ(cause, "QUOTA_EXCEEDED");
    EXPECT_EQ(report(), 204);
    EXPECT_EQ(peers.notifications, 1) << "a notification that is not paid is not sent";
    EXPECT_TRUE(pays(2 * kOneCall));

    ::kill(chf_->pid(), SIGKILL);
    chf_->wait_for_exit();
    EXPECT_EQ(send("GET", kBdt), 500);
}

TEST_F(NefCharging, WithAllowACallIsServedWithoutTheChfAndChargedLater) {
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "IEC"}, {"no_answer", "allow"}, {"rating_group", 44}}));
    ::kill(chf_->pid(), SIGKILL);
    chf_->wait_for_exit();
    EXPECT_EQ(send("GET", kBdt), 200);
    start_chf();
    EXPECT_TRUE(pays(kOneCall));
}

TEST_F(NefCharging, OnlyTheChosenApisAreCharged) {
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "PEC"},
                                   {"rating_group", 44},
                                   {"apis", {"3gpp-bdt"}},
                                   {"charge", {"INVOCATION"}}}));
    EXPECT_EQ(send("POST", kMonitoring, monitoring()), 201);
    EXPECT_EQ(report(), 204);
    EXPECT_EQ(send("GET", kBdt), 200);
    EXPECT_EQ(peers.notifications, 1);
    EXPECT_TRUE(pays(kOneCall));
}

// Each API can have its own price.
TEST_F(NefCharging, AnApiCanHaveItsOwnRatingGroup) {
    ASSERT_NO_FATAL_FAILURE(
        start({{"mode", "PEC"}, {"rating_group", 0}, {"rating_groups", {{"3gpp-bdt", 44}}}}));
    EXPECT_EQ(send("POST", kMonitoring, monitoring()), 201);
    EXPECT_EQ(send("GET", kBdt), 200);
    EXPECT_TRUE(pays(kOneCall)) << "only the API with the priced rating group costs";
}

// ADR-1010, "Found or free": the search for a tag is paid when the tag answers.
TEST_F(NefCharging, ASearchCostsOnlyWhenTheTagAnswers) {
    ASSERT_NO_FATAL_FAILURE(
        start({{"mode", "PEC"}, {"rating_group", 44}, {"only_results", {"3gpp-aiot"}}}));
    // What the AIOTF tells the NEF at the end of a search.
    const auto search = [&](const json& result) {
        const auto told = peers.notifications.load();
        ASSERT_EQ(send("POST",
                       std::string(kNef) + "/3gpp-aiot/v1/request-inv",
                       {{"afId", "warehouse-app"},
                        {"notifUri", peers.base() + "/af/notify"},
                        {"targetDevices", {{"devices", {"iJmfcAAAAAE="}}}}}),
                  200);
        for (const auto& one : result) {
            ASSERT_EQ(send("POST", peers.callback(), one), 204);
        }
        EXPECT_TRUE(nf_test::wait_until_ready(
            [&] { return peers.notifications == told + static_cast<int>(result.size()); }, 10s));
    };
    const json end{{"transId", "1"}, {"lastRepInd", true}};
    auto nothing = end;
    nothing["failCause"] = "NO_SUCC_INV_RESP";
    search(json::array({nothing}));
    EXPECT_TRUE(pays(0.0)) << "nothing was found";
    const json found{{"transId", "1"},
                     {"devicesRepData", json::array({{{"deviceId", "iJmfcAAAAAE="}}})}};
    search(json::array({found, end}));
    EXPECT_TRUE(pays(kOneCall)) << "once, not again for the end of the search";
    EXPECT_EQ(send("GET", kBdt), 200);
    EXPECT_TRUE(pays(2 * kOneCall)) << "the other APIs are charged as before";
}

// The AF identifier in the path decides who pays, so it must be the caller's own.
TEST_F(NefCharging, ACallerCannotLetAnotherAfPay) {
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "PEC"}, {"rating_group", 44}},
                                  {{nf_test::kTestAfInstanceId, {"af-0897"}}}));
    EXPECT_EQ(send("GET", std::string(kNef) + "/3gpp-bdt/v1/af-other/subscriptions"), 403);
    EXPECT_EQ(cause, "REQUEST_NOT_AUTHORIZED");
    EXPECT_TRUE(pays(0.0));
    EXPECT_EQ(send("GET", kBdt), 200);
    EXPECT_TRUE(pays(kOneCall));
}

// ADR-0994: an application that came through CAPIF pays for its calls as any other, and a call
// that its CAPIF token does not allow costs nothing.
TEST_F(NefCharging, AnApiInvokerOfCapifPaysForItsCalls) {
    if (std::getenv("CAPIF_REDIS_URL") == nullptr) {
        GTEST_SKIP() << "CAPIF_REDIS_URL is not set";
    }
    const auto state = std::filesystem::temp_directory_path() /
                       ("nef-charging-capif-" + std::to_string(::getpid()));
    std::filesystem::create_directories(state);
    capif = {{"enabled", true}, {"state_dir", state.string()}};
    nf_test::SpawnedProcess ccf(CAPIF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7826));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7827));
    json functions{{nf_test::kTestAfInstanceId, {"af-0897"}}};
    ASSERT_NO_FATAL_FAILURE(start({{"mode", "IEC"}, {"rating_group", 44}}, functions));

    json domain;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            std::ifstream in(state / "domain.json");
            domain = json::parse(in, nullptr, false);
            return domain.is_object() && std::filesystem::exists(state / "subscription");
        },
        20s));
    std::string aef;
    for (const auto& f : domain["apiProvFuncs"]) {
        if (f.value("apiProvFuncRole", "") == "AEF") {
            aef = f.value("apiProvFuncId", "");
        }
    }
    capif_test::Invoker invoker({"3gpp-bdt"});
    ASSERT_EQ(invoker.negotiate(aef, {"OAUTH"}).status, 201);
    const auto answer = invoker.token("&scope=3gpp%23" + aef + "%3A3gpp-bdt");
    ASSERT_EQ(answer.status, 200) << answer.body;
    const auto token = json::parse(answer.body).value("access_token", "");
    const auto call = [&](const char* url) {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = url;
        req.headers.emplace("authorization", "Bearer " + token);
        const auto r = invoker.client->send(req);
        return r ? r->status : 0;
    };
    // The AF that pays is not one of this API invoker yet.
    EXPECT_EQ(call(kBdt), 403);
    EXPECT_TRUE(pays(0.0));
    nef_.reset();
    functions[invoker.id] = {"af-0897"};
    ASSERT_NO_FATAL_FAILURE(restart_nef(functions));

    EXPECT_EQ(call(kBdt), 200);
    EXPECT_TRUE(pays(kOneCall));
    EXPECT_EQ(call(kMonitoring), 403) << "the token is not for this API";
    EXPECT_TRUE(pays(kOneCall));
    peers.credit = peers.spent() + kOneCall / 2;
    EXPECT_EQ(call(kBdt), 403) << "no credit";
    EXPECT_TRUE(pays(kOneCall));
    std::filesystem::remove_all(state);
}

} // namespace
