// ADR-0913: N88 (TS 29.556) with a real NRF and EASDF. The test is the SMF, the phone and the DNS
// servers of the network and of the edge.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "dns_server.hpp"
#include "resolver.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using easdf::Bytes;
using nlohmann::json;
using namespace std::chrono_literals;

constexpr unsigned short kDnsPort = 15353;
constexpr unsigned short kCentral = 15354;
constexpr unsigned short kSmfPort = 17841;
const std::string kBase = "https://127.0.0.1:7841";
const std::string kContexts = kBase + "/neasdf-dnscontext/v1/dns-contexts";
const std::string kPattern =
    kBase + "/neasdf-baselinednspattern/v1/base-dns-patterns/setId=set1/edge/video";

Bytes query(const std::string& name) {
    Bytes out{0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
    for (std::size_t at = 0; at < name.size();) {
        const auto dot = std::min(name.find('.', at), name.size());
        out.push_back(static_cast<std::uint8_t>(dot - at));
        out.insert(out.end(),
                   name.begin() + static_cast<std::ptrdiff_t>(at),
                   name.begin() + static_cast<std::ptrdiff_t>(dot));
        at = dot + 1;
    }
    out.insert(out.end(), {0, 0, 1, 0, 1});
    return out;
}

// The settings of the EASDF for this test, before it starts.
struct Settings {
    std::string file =
        (std::filesystem::temp_directory_path() / ("easdf-" + std::to_string(::getpid()) + ".json"))
            .string();
    Settings() {
        std::ifstream shipped(CONFIG_DIR "/easdf.json");
        auto config = json::parse(shipped);
        config["dns_bind_addresses"] = {"127.0.0.1"};
        config["dns_port"] = kDnsPort;
        config["phone_networks"] = {"127.0.0.1/32"};
        config["dns_servers"] = {"127.0.0.1:" + std::to_string(kCentral)};
        config["smf_answer_time_ms"] = 1000;
        std::ofstream(file) << config.dump();
        ::setenv("EASDF_CONFIG_FILE", file.c_str(), 1);
    }
    ~Settings() {
        ::unsetenv("EASDF_CONFIG_FILE");
        std::filesystem::remove(file);
    }
};

class EasdfEndToEnd : public ::testing::Test {
protected:
    Settings settings_;
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess easdf_{EASDF_PATH};
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work_ =
        boost::asio::make_work_guard(ioc_);
    std::optional<easdf::DnsServer> central_;
    std::optional<sbi_core::http2::Server> smf_;
    std::vector<std::jthread> threads_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<json> reports_;
    std::optional<easdf::DnsMessage> asked_;
    int smf_status_ = 204;

    void SetUp() override {
        easdf::DnsServer::Config config;
        config.listen = {"127.0.0.1"};
        config.port = kCentral;
        central_.emplace(
            ioc_, config, [this](const Bytes&, const Bytes& packet, const auto& reply) {
                {
                    const std::lock_guard lock(mutex_);
                    asked_ = easdf::parse(packet);
                }
                reply(easdf::answer(packet, {{192, 0, 2, 9}}, 60));
            });
        smf_.emplace(ioc_,
                     "127.0.0.1",
                     kSmfPort,
                     sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/smf/cert.pem",
                                                .key_path = CERTS_DIR "/smf/key.pem",
                                                .ca_path = CERTS_DIR "/ca/ca.crt",
                                                .verify = {}});
        smf_->add_route("POST", "/dns-events/1", [this](const sbi_core::http2::Request& req) {
            const std::lock_guard lock(mutex_);
            for (const auto& one : json::parse(req.body).at("eventreportList")) {
                reports_.push_back(one);
            }
            changed_.notify_all();
            if (smf_status_ == 404) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "gone", "DNS_CONTEXT_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = smf_status_;
            return resp;
        });
        smf_->start();
        for (int i = 0; i < 3; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
        ASSERT_TRUE(nf_test::wait_tcp_listening(7841));
        ASSERT_TRUE(nf_test::wait_registered("EASDF", "neasdf-dnscontext"));
        nf_test::attach_test_tokens(client_);
    }
    void TearDown() override {
        ioc_.stop();
        threads_.clear();
    }

    sbi_core::http2::ClientResponse send(const std::string& method,
                                         const std::string& url,
                                         const json& body = json(),
                                         const std::string& type = "application/json") {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        EXPECT_TRUE(resp.has_value()) << resp.error();
        return resp.value_or(sbi_core::http2::ClientResponse{});
    }
    json patch(const std::string& op, const std::string& path, const json& value) {
        return json::array({json{{"op", op}, {"path", path}, {"value", value}}});
    }
    // The answer, or nothing within `limit`.
    std::optional<easdf::DnsMessage> ask(const std::string& name,
                                         std::chrono::milliseconds limit = 4000ms) {
        const auto local = boost::asio::ip::make_address("127.0.0.1");
        boost::asio::ip::udp::socket socket(ioc_, {local, 0});
        const timeval most{.tv_sec = limit.count() / 1000,
                           .tv_usec = (limit.count() % 1000) * 1000};
        ::setsockopt(socket.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &most, sizeof(most));
        socket.send_to(boost::asio::buffer(query(name)),
                       boost::asio::ip::udp::endpoint(local, kDnsPort));
        Bytes out(4096);
        const auto got = ::recv(socket.native_handle(), out.data(), out.size(), 0);
        if (got <= 0) {
            return std::nullopt;
        }
        out.resize(static_cast<std::size_t>(got));
        return easdf::parse(out);
    }
    json report(std::size_t number) {
        std::unique_lock lock(mutex_);
        EXPECT_TRUE(changed_.wait_for(lock, 5s, [&] { return reports_.size() >= number; }));
        return reports_.size() >= number ? reports_[number - 1] : json::object();
    }

    sbi_core::http2::Client client_{sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/af/cert.pem",
        .key_path = CERTS_DIR "/af/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
        .verify = {},
    }};
};

json context(const json& actions) {
    return json{{"ueIpv4Addr", "127.0.0.1"},
                {"dnn", "internet"},
                {"sNssai", {{"sst", 1}, {"sd", "000001"}}},
                {"notifyUri", "https://127.0.0.1:" + std::to_string(kSmfPort) + "/dns-events/1"},
                {"dnsRules",
                 {{"edge",
                   {{"dnsRuleId", "1"},
                    {"precedence", 1},
                    {"dnsRspMdtList",
                     {{"r",
                       {{"mdtId", "r"},
                        {"easIpv4AddrRanges",
                         json::array({json{{"start", "192.0.2.0"}, {"end", "192.0.2.255"}}})}}}}},
                    {"actionList", actions}}}}}};
}

// TS 23.548 6.2.3.2.2, steps 2 to 19 as the EASDF sees them.
TEST_F(EasdfEndToEnd, ThePhoneGetsItsAnswerWhenTheSmfHasMadeTheWay) {
    const auto made =
        send("POST",
             kContexts,
             context({{"b", {{"applyAction", "BUFFER"}}}, {"r", {{"applyAction", "REPORT"}}}}));
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_EQ(json::parse(made.body), (json{{"easdfIpv4Addr", "127.0.0.1"}}));
    const auto location = made.headers.find("location")->second;
    ASSERT_TRUE(location.starts_with(kContexts + "/")) << location;

    std::optional<easdf::DnsMessage> answer;
    {
        std::jthread phone([&] { answer = ask("video.example"); });
        const auto got = report(1);
        EXPECT_EQ(got["dnsRspReport"]["fqdn"], "video.example");
        EXPECT_EQ(got["dnsRspReport"]["easIpv4Addresses"], json::array({"192.0.2.9"}));
        const json go{{"dnsMsgId", got.value("dnsMsgId", "")},
                      {"actionList", {{"a", {{"applyAction", "FORWARD"}}}}}};
        const auto done = send(
            "PATCH", location, patch("add", "/dnsRules/go", go), "application/json-patch+json");
        EXPECT_EQ(done.status, 204) << done.body;
    }
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->addresses, (std::vector<Bytes>{{192, 0, 2, 9}}));

    // The SMF says nothing: the phone has its answer all the same, a little later.
    EXPECT_TRUE(ask("video.example").has_value());
    report(2);

    EXPECT_EQ(send("PATCH", location, patch("add", "/dnsRules", 1)).status, 415);
    EXPECT_EQ(send("PATCH",
                   location,
                   patch("replace", "/dnsRules/edge/precedence", "x"),
                   "application/json-patch+json")
                  .status,
              400);
    EXPECT_EQ(send("DELETE", location).status, 204);
    const auto gone = send("DELETE", location);
    EXPECT_EQ(gone.status, 404);
    EXPECT_EQ(json::parse(gone.body).value("cause", ""), "DNS_CONTEXT_NOT_FOUND");
    EXPECT_TRUE(ask("video.example").has_value()) << "without a context: as any DNS server";
    const std::lock_guard lock(mutex_);
    EXPECT_EQ(reports_.size(), 2U);
}

TEST_F(EasdfEndToEnd, ABaselinePatternHasTheRulesOfManyPhones) {
    const json pattern{
        {"baseDnsMdtList",
         {{"m",
           {{"mdtId", "m"},
            {"dnsQueryMdtList",
             {{"q",
               {{"mdtId", "q"},
                {"fqdnPatternList", json::array({json{{"regex", "(.*\\.)?example"}}})}}}}}}}}},
        {"baseDnsAitList",
         {{"i",
           {{"aitId", "i"},
            {"ecsOption",
             {{"sourcePrefixLength", 24}, {"ipAddr", {{"ipv4Addr", "198.51.100.0"}}}}}}}}}};
    auto data = context(json::object());
    data["dnsRules"]["edge"] =
        json{{"dnsRuleId", "1"},
             {"precedence", 1},
             {"baseDnsQueryMdtList",
              json::array(
                  {json{{"baseDnsMdtList",
                         json::array({json{{"baseDnsPatternUri", kPattern}, {"mdtId", "m"}}})}}})},
             {"actionList",
              {{"a",
                {{"applyAction", "FORWARD"},
                 {"fwdParas",
                  {{"ecsOptionInfo",
                    {{"baseDnsAitId", {{"baseDnsPatternUri", kPattern}, {"aitId", "i"}}}}}}}}}}}};
    const auto early = send("POST", kContexts, data);
    EXPECT_EQ(early.status, 400);
    EXPECT_EQ(json::parse(early.body).value("cause", ""), "BASELINE_DNS_PATTERN_UNKNOWN");

    const auto made = send("PUT", kPattern, pattern);
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_EQ(made.headers.find("location")->second, kPattern);
    EXPECT_EQ(send("PUT", kPattern, pattern).status, 204);
    ASSERT_EQ(send("POST", kContexts, data).status, 201);
    const auto subnet_seen = [&](const std::string& name) {
        EXPECT_TRUE(ask(name).has_value());
        const std::lock_guard lock(mutex_);
        return asked_->subnet.has_value() ? easdf::text_of(asked_->subnet->address) : "none";
    };
    EXPECT_EQ(subnet_seen("www.example"), "198.51.100.0");
    EXPECT_EQ(subnet_seen("www.example.org"), "none");
    EXPECT_EQ(send("PATCH",
                   kPattern,
                   patch("replace", "/baseDnsAitList/i/ecsOption/ipAddr/ipv4Addr", "203.0.113.0"),
                   "application/json-patch+json")
                  .status,
              204);
    EXPECT_EQ(subnet_seen("www.example"), "203.0.113.0");
    EXPECT_EQ(send("DELETE", kPattern).status, 204);
    EXPECT_EQ(json::parse(send("DELETE", kPattern).body).value("cause", ""),
              "BASELINE_DNS_PATTERN_NOT_FOUND");
}

TEST_F(EasdfEndToEnd, AContextThatTheSmfDoesNotKnowEnds) {
    const auto made = send("POST", kContexts, context({{"r", {{"applyAction", "REPORT"}}}}));
    ASSERT_EQ(made.status, 201);
    {
        const std::lock_guard lock(mutex_);
        smf_status_ = 404;
    }
    EXPECT_TRUE(ask("video.example").has_value());
    report(1);
    long status = 204;
    for (int i = 0; i < 50 && status != 404; ++i) {
        std::this_thread::sleep_for(50ms);
        status = send("PATCH",
                      made.headers.find("location")->second,
                      patch("add", "/supportedFeatures", "0"),
                      "application/json-patch+json")
                     .status;
    }
    EXPECT_EQ(status, 404);
}

TEST_F(EasdfEndToEnd, NobodyWithoutATokenMakesRules) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = kContexts;
    req.headers.emplace("content-type", "application/json");
    req.body = context({{"d", {{"applyAction", "DISCARD"}}}}).dump();
    const auto resp = nf_test::test_af_client().send(req);
    ASSERT_TRUE(resp.has_value());
    EXPECT_EQ(resp->status, 401);
}

} // namespace
