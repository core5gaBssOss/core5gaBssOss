// ADR-0856: the traffic generator of tools/service-traffic-gen against the real nrf and chf. VoNR
// and VoLTE share a rating group and differ only in Access-Network-Information; 2G and 3G differ in
// the CAMEL service key. Each has its own price per second, so the money shows which was charged.
// The product catalogue and the balance management are scripted here.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "traffic.hpp"
#include "udr_test_provisioning.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

json price(const std::string& id, int rating_group, double per_minute, json scope) {
    json uses = json::array(
        {{{"name", "ratingGroup"},
          {"productSpecCharacteristicValue", json::array({{{"value", rating_group}}})}}});
    if (!scope.empty()) {
        uses.push_back({{"name", "chargingScope"},
                        {"productSpecCharacteristicValue", json::array({{{"value", scope}}})}});
    }
    return {{"id", id},
            {"name", id},
            {"price", {{"value", per_minute}, {"unit", "EUR"}}},
            {"unitOfMeasure", {{"amount", 1.0}, {"units", "MIN"}}},
            {"prodSpecCharValueUse", uses}};
}

// 5.00 for 100 SMS on the CHF's sms_rating_group.
json sms_price() {
    auto p = price("sms", 5, 5.0, json::object());
    p["unitOfMeasure"] = {{"amount", 100.0}, {"units", "unit"}};
    return p;
}

constexpr const char* kAccess = "Ro.Service-Information.IMS-Information.Access-Network-Information";

class Bss {
public:
    Bss() : server_(ioc_, "127.0.0.1", 0, test_tls()) {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        const std::vector<json> prices{
            price("vonr", 4312, 0.60, {{"protocol", "Ro"}, {kAccess, "3GPP-NR-FDD"}}),
            price("volte", 4312, 1.20, {{"protocol", "Ro"}, {kAccess, "3GPP-E-UTRAN-FDD"}}),
            price("3g", 4313, 1.80, json::object()),
            price("2g", 4314, 2.40, json::object()),
            sms_price()};
        json offerings = json::array();
        for (const auto& p : prices) {
            offerings.push_back({{"id", "o-" + p.at("id").get<std::string>()},
                                 {"name", p.at("id")},
                                 {"isSellable", true},
                                 {"lifecycleStatus", "Active"},
                                 {"productOfferingPrice", json::array({{{"id", p.at("id")}}})}});
            server_.add_route(
                "GET",
                catalog + "/productOfferingPrice/" + p.at("id").get<std::string>(),
                [p](const http2::Request&) { return http2::Response::json(200, p.dump()); });
        }
        const auto answer = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route("GET", catalog + "/productOffering", answer(offerings));
        server_.add_route("GET", catalog + "/productOfferingPrice", answer(json(prices)));
        server_.add_route("GET", prepay + "/bucket", answer(json::array()));
        server_.add_route("POST", prepay + "/reserveBalance", [this](const http2::Request& req) {
            auto body = json::parse(req.body);
            const double amount = body.at("amount").at("amount").get<double>();
            const std::lock_guard<std::mutex> lock(mutex_);
            const bool covered = has_credit || amount <= 0;
            held_ += covered ? amount : 0;
            body["id"] = "r";
            body["status"] = covered ? "completed" : "failed";
            return http2::Response::json(201, body.dump());
        });
        server_.add_route("POST", prepay + "/adjustBalance", [this](const http2::Request& req) {
            auto body = json::parse(req.body);
            const std::lock_guard<std::mutex> lock(mutex_);
            spent_ -= body.at("amount").at("amount").get<double>();
            body["id"] = "a";
            body["status"] = "completed";
            return http2::Response::json(201, body.dump());
        });
        server_.start();
        for (int i = 0; i < 2; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Bss() {
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    Bss(const Bss&) = delete;
    Bss& operator=(const Bss&) = delete;
    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    double held() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return held_;
    }
    double spent() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return spent_;
    }
    std::atomic<bool> has_credit{true};

private:
    std::mutex mutex_;
    double held_ = 0;
    double spent_ = 0;
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::vector<std::thread> threads_;
};

json settings() {
    const auto service = [](const char* name, const char* protocol, int rg, const char* access) {
        return json{{"name", name},
                    {"protocol", protocol},
                    {"share", 1},
                    {"rating_group", rg},
                    {"access_network", access},
                    {"first_imsi", "999700000856001"},
                    {"subscribers", 50},
                    {"mean_seconds", 60},
                    {"max_seconds", 200}};
    };
    return {{"chf",
             {{"host", "127.0.0.1"},
              {"diameter_port", 3868},
              {"cap_port", 2905},
              {"ro_connections", 2},
              {"origin_realm", "ims.example"},
              {"destination_realm", "example.com"},
              {"requested_seconds", 60},
              {"answer_timeout_ms", 5000}}},
            {"calls_per_second", 50},
            {"workers", 8},
            {"seed", 856},
            {"max_calls", 60},
            {"services",
             json::array({service("vonr", "ro", 4312, "3GPP-NR-FDD"),
                          service("volte", "ro", 4312, "3GPP-E-UTRAN-FDD"),
                          service("3g", "cap", 4313, ""),
                          service("2g", "cap", 4314, "")})}};
}

class ServiceTraffic : public ::testing::Test {
protected:
    void SetUp() override {
        // spdlog comes from vcpkg without -fsanitize=thread, so TSan does not see that its registry
        // is made once. Make it before the generator's threads log (the tool does it in main()).
        spdlog::default_logger();
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        ::setenv("CHF_PRODUCT_CATALOG_BASE", bss.base().c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss.base().c_str(), 1);
        chf_.emplace(CHF_PATH);
        ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
        ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
        nf_test::wait_tcp_listening(3868);
        nf_test::register_test_af();
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                http2::ClientRequest req;
                req.method = "POST";
                req.url = "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata";
                req.headers.emplace("content-type", "application/json");
                req.body = "{}";
                const auto r = client_.send(req);
                return r && r->status == 400;
            },
            20s))
            << "chf never became reachable";
    }
    json run(const json& file) {
        service_traffic::Generator generator(service_traffic::config_of(file));
        const std::atomic<bool> stop{false};
        generator.run(stop);
        return generator.report().at("services");
    }
    Bss bss;
    http2::Client client_{test_tls()};

private:
    std::optional<nf_test::SpawnedProcess> nrf_, chf_;
};

} // namespace

TEST_F(ServiceTraffic, EveryCallIsChargedForItsSecondsAtItsOwnPrice) {
    const auto services = run(settings());
    double due = 0;
    std::uint64_t renewals = 0;
    for (const auto& [name, per_second] : std::map<std::string, double>{
             {"vonr", 0.01}, {"volte", 0.02}, {"3g", 0.03}, {"2g", 0.04}}) {
        const auto& s = services.at(name);
        EXPECT_GT(s.at("attempted"), 0) << name;
        EXPECT_EQ(s.at("completed"), s.at("attempted")) << name << " " << s.dump();
        due += s.at("seconds").get<double>() * per_second;
        renewals += s.at("renewals").get<std::uint64_t>();
    }
    EXPECT_GT(renewals, 0U) << "no call outlasted its first period";
    EXPECT_NEAR(bss.spent(), due, 1e-3);
    EXPECT_NEAR(bss.held(), 0.0, 1e-6);
}

TEST_F(ServiceTraffic, WithoutCreditEveryCallIsRefusedAndNothingIsPaid) {
    bss.has_credit = false;
    auto file = settings();
    file["max_calls"] = 12;
    for (const auto& [name, s] : run(file).items()) {
        EXPECT_EQ(s.at("refused"), s.at("attempted")) << name << " " << s.dump();
        EXPECT_EQ(s.at("seconds"), 0) << name;
    }
    EXPECT_NEAR(bss.spent(), 0.0, 1e-9);
}

// Phone to phone through the real smsf, smsc, udm and udr. The sender's and the recipient's SMS are
// charged (config/smsf.json charge_mo, charge_mt), so each delivered SMS costs twice 0.05.
TEST_F(ServiceTraffic, EverySmsIsDeliveredAndChargedAtBothPhones) {
    const std::string first = "9997000008561" + std::to_string(10 + ::getpid() % 80);
    const auto msisdn = [](int i) { return std::to_string(99970008561000 + i); };
    auto file = settings();
    file["max_calls"] = 12;
    file["calls_per_second"] = 10;
    file["services"] = json::array({{{"name", "sms"},
                                     {"protocol", "sms"},
                                     {"share", 1},
                                     {"first_imsi", first},
                                     {"subscribers", 4}}});
    file["sms"] = {{"nrf_base_url", "https://127.0.0.1:7777"},
                   {"smsf_base_url", "https://127.0.0.1:7793"},
                   {"listen_address", "127.0.0.1"},
                   {"listen_port", 7899},
                   {"nf_instance_id", "00000000-0000-4000-8000-000000000856"},
                   {"amf_id", "00000000-0000-4000-8000-000000000857"},
                   {"cert", CERTS_DIR "/af/cert.pem"},
                   {"key", CERTS_DIR "/af/key.pem"},
                   {"ca", CERTS_DIR "/ca/ca.crt"},
                   {"first_imsi", first},
                   {"first_msisdn", msisdn(0)},
                   {"service_centre", "99970000000"},
                   {"answer_timeout_ms", 20000},
                   {"phone_workers", 2},
                   {"heartbeat_seconds", 1},
                   {"delivery_wait_seconds", 40}};

    // The NRF issues namf-* tokens only while an AMF is registered.
    nf_test::register_test_nf("00000000-0000-4000-8000-000000000857", "AMF");
    std::ifstream in(SMSF_CONFIG_TEMPLATE);
    auto smsf_config = json::parse(in);
    smsf_config["amf_base_url"] = "https://127.0.0.1:7899";
    const std::string path = std::string(::testing::TempDir()) + "service_traffic_smsf.json";
    std::ofstream(path) << smsf_config.dump();
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::wait_tcp_listening(7781);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::wait_tcp_listening(7780);
    ::setenv("SMSF_CONFIG_FILE", path.c_str(), 1);
    nf_test::SpawnedProcess smsf(SMSF_PATH);
    ::unsetenv("SMSF_CONFIG_FILE");
    nf_test::wait_tcp_listening(7793);
    nf_test::SpawnedProcess smsc(SMSC_PATH);
    nf_test::wait_tcp_listening(7832);
    ASSERT_TRUE(nf_test::wait_registered("UDM", "nudm-ueau")); // the SMSF asks it
    for (int i = 0; i < 4; ++i) {
        const auto supi = "imsi-" + std::to_string(std::stoull(first) + static_cast<unsigned>(i));
        const auto made = nf_test::provision_subscriber(supi, msisdn(i));
        ASSERT_TRUE(made.has_value()) << made.error();
    }

    service_traffic::Generator generator(service_traffic::config_of(file));
    const std::atomic<bool> stop{false};
    generator.run(stop);
    const auto report = generator.report();
    // Its heart-beats keep it registered all the time. Refused ones let the NRF drop it for a
    // while, again and again, and it gets no new tokens then.
    http2::Client client(nf_test::test_af_client().tls());
    nf_test::attach_test_tokens(client);
    http2::ClientRequest instance;
    instance.method = "GET";
    instance.url =
        "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000856";
    int looked = 0;
    int gone = 0;
    for (const auto until = std::chrono::steady_clock::now() + 12s;
         std::chrono::steady_clock::now() < until;
         std::this_thread::sleep_for(50ms)) {
        const auto registered = client.send(instance);
        ++looked;
        gone += registered && registered->status == 200 ? 0 : 1;
    }
    EXPECT_GT(looked, 50);
    EXPECT_EQ(gone, 0) << "of " << looked;
    EXPECT_EQ(report.at("services").at("sms").at("completed"), 12) << report.dump();
    EXPECT_EQ(report.at("sms_delivered"), 12) << report.dump();
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return std::abs(bss.spent() - 24 * 0.05) < 1e-6 && std::abs(bss.held()) < 1e-6; },
        15s))
        << "spent " << bss.spent() << ", held " << bss.held();
}

TEST(ServiceTrafficPlan, TheSameSeedGivesTheSameCallsWithinTheSettings) {
    const auto config = service_traffic::config_of(settings());
    std::set<std::size_t> services;
    for (std::uint64_t n = 0; n < 500; ++n) {
        const auto call = service_traffic::call_of(config, n);
        const auto again = service_traffic::call_of(config, n);
        EXPECT_EQ(call.imsi, again.imsi);
        EXPECT_EQ(call.seconds, again.seconds);
        EXPECT_GE(call.imsi, "999700000856001");
        EXPECT_LE(call.imsi, "999700000856050");
        EXPECT_GE(call.seconds, 1U);
        EXPECT_LE(call.seconds, 200U);
        services.insert(call.service);
    }
    EXPECT_EQ(services.size(), 4U);
}

TEST(ServiceTrafficPlan, SettingsThatMakeNoSenseAreRefused) {
    for (const auto& [key, value] : std::map<std::string, json>{{"protocol", "sip"},
                                                                {"first_imsi", "123"},
                                                                {"subscribers", 0},
                                                                {"max_seconds", 90000}}) {
        auto file = settings();
        file["services"][0][key] = value;
        EXPECT_THROW(service_traffic::config_of(file), std::exception) << key;
    }
    std::ifstream in(TRAFFIC_CONFIG);
    EXPECT_NO_THROW(service_traffic::config_of(json::parse(in))) << "the shipped settings";
}
