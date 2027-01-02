// The MBSTF with the real nrf over mTLS and OAuth2 (ADR-1098): Nmbstf_MBSDistributionSession of
// TS 29.581 V19 5.2.2. The packets themselves are in test_mbstf_distribution.cpp.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "TS29580_Nmbsf_MBSUserDataIngestSession_grp.hpp" // TS 29.581 is in this group
#include "content_source.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

TEST(MbstfContent, ComesOnlyFromServersThatTheOperatorNamed) {
    const mbstf::ContentRules rules{.hosts = {"cdn.example.com", "*.tv.example", "127.0.0.1"},
                                    .most_octets = 1};
    for (const char* good : {"https://cdn.example.com/a",
                             "https://CDN.example.com:8443/a?b",
                             "https://a.b.tv.example/",
                             "https://127.0.0.1:1/x"}) {
        EXPECT_TRUE(mbstf::may_fetch(rules, good)) << good;
    }
    for (const char* bad : {"http://cdn.example.com/a",
                            "https://nrf:7777/nnrf-nfm/v1/nf-instances",
                            "https://tv.example/",
                            "https://eviltv.example/",
                            "https://cdn.example.com@nrf/a",
                            "https://cdn.example.com\\@nrf/a",
                            "https://nrf/cdn.example.com",
                            "https://nrf#cdn.example.com",
                            "https:///a",
                            "file:///etc/passwd",
                            ""}) {
        EXPECT_FALSE(mbstf::may_fetch(rules, bad)) << bad;
    }
    EXPECT_FALSE(mbstf::may_fetch({.hosts = {}, .most_octets = 1}, "https://cdn.example.com/a"));
    EXPECT_TRUE(mbstf::may_fetch({.hosts = {"*"}, .most_octets = 1}, "https://any.example/a"));
}

http2::TlsConfig tls(const std::string& who) {
    return {.cert_path = CERTS_DIR "/" + who + "/cert.pem",
            .key_path = CERTS_DIR "/" + who + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Mbstf : public ::testing::Test {
protected:
    Mbstf()
        : studio_(ioc_, "127.0.0.1", 0, tls("hello-nf")), upf_(::socket(AF_INET, SOCK_DGRAM, 0)) {
        studio_.add_route("GET", "/in/{name}", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            asked_.push_back(req.path_params.at("name"));
            http2::Response out;
            out.status = 200;
            out.headers.emplace("content-type", "text/plain");
            out.body = req.path_params.at("name") == "big" ? std::string(1'000'001, 'x')
                                                           : "pulled from the studio";
            return out;
        });
        studio_.add_route("POST", "/news", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            told_.push_back(json::parse(req.body));
            http2::Response out;
            out.status = 204;
            return out;
        });
        studio_.start();
        thread_ = std::thread([this] { ioc_.run(); });
        sockaddr_in at{};
        at.sin_family = AF_INET;
        ::inet_pton(AF_INET, "127.0.0.1", &at.sin_addr);
        EXPECT_EQ(::bind(upf_, reinterpret_cast<sockaddr*>(&at), sizeof at), 0);
        socklen_t size = sizeof at;
        ::getsockname(upf_, reinterpret_cast<sockaddr*>(&at), &size);
        upf_port_ = ntohs(at.sin_port);
        const timeval wait{.tv_sec = 0, .tv_usec = 200'000};
        ::setsockopt(upf_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    }
    ~Mbstf() override {
        mbstf_.reset();
        guard_.reset();
        ioc_.stop();
        thread_.join();
        ::close(upf_);
    }
    void SetUp() override {
        const char* env = std::getenv("TEST_REDIS_URL");
        const std::string valkey = env != nullptr ? env : "tcp://127.0.0.1:6379";
        try {
            sw::redis::Redis redis(valkey);
            std::vector<std::string> keys;
            redis.keys("mbstf-test*", std::back_inserter(keys));
            for (const auto& key : keys) {
                redis.del(key);
            }
        } catch (const sw::redis::Error& e) {
            GTEST_SKIP() << "no Valkey: " << e.what();
        }
        std::ifstream in(std::string(CONFIG_TEMPLATES) + "/mbstf.json");
        auto config = json::parse(in);
        config.merge_patch({{"state_name", "mbstf-test"},
                            {"redis_url", valkey},
                            {"content_hosts", {"127.0.0.1"}},
                            {"max_object_mbytes", 1},
                            {"max_sessions", 2},
                            {"notification_retry_ms", 200}});
        const auto file = std::string(::testing::TempDir()) + "mbstf-test.json";
        std::ofstream(file) << config.dump();
        ::setenv("MBSTF_CONFIG_FILE", file.c_str(), 1);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        start_mbstf();
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] { return send("GET", sessions_ + "/none").status == 404; }, 20s));
    }
    void TearDown() override { ::unsetenv("MBSTF_CONFIG_FILE"); }
    void start_mbstf() {
        mbstf_.emplace(MBSTF_PATH);
        nf_test::wait_tcp_listening(7863);
    }

    struct Answer {
        int status = 0;
        json body;
        std::string location;
        std::string cause() const { return body.is_object() ? body.value("cause", "") : ""; }
    };
    Answer send(const std::string& method, const std::string& url, const json& body = json()) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type",
                                method == "PATCH" ? "application/json-patch+json"
                                                  : "application/json");
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        if (!resp.has_value()) {
            return {};
        }
        const auto at = resp->headers.find("location");
        return {static_cast<int>(resp->status),
                json::parse(resp->body, nullptr, false),
                at == resp->headers.end() ? "" : at->second};
    }
    int put(const std::string& url, const std::string& content) { // as a provider: without a token
        http2::Client provider(tls("hello-nf"));
        http2::ClientRequest req;
        req.method = "PUT";
        req.url = url;
        req.body = content;
        const auto resp = provider.send(req);
        return resp.has_value() ? static_cast<int>(resp->status) : 0;
    }
    std::string studio() const {
        return "https://127.0.0.1:" + std::to_string(studio_.local_port());
    }
    json session(const std::string& state, const json& data) const {
        return {{"distSession",
                 {{"distSessionId", "film"},
                  {"distSessionState", state},
                  {"mbUpfTunAddr", {{"ipv4Addr", "127.0.0.1"}, {"portNumber", upf_port_}}},
                  {"upTrafficFlowInfo",
                   {{"destIpAddr", {{"ipv4Addr", "232.0.0.1"}}},
                    {"srcIpAddr", {{"ipv4Addr", "10.0.0.1"}}},
                    {"portNumber", 5005},
                    {"transportSessionId", 7}}},
                  {"mbr", "20 Mbps"},
                  {"objDistributionData", data}}}};
    }
    // Whether a packet that ends with `content` comes to the UPF.
    bool is_sent(const std::string& content, int packets = 50) const {
        std::array<char, 2048> got{};
        for (int i = 0; i < packets; ++i) {
            const auto size = ::recv(upf_, got.data(), got.size(), 0);
            if (size > 0 &&
                std::string_view(got.data(), static_cast<std::size_t>(size)).ends_with(content)) {
                return true;
            }
        }
        return false;
    }
    // The events that were told, in order.
    std::vector<std::string> events() {
        const std::lock_guard lock(mutex_);
        std::vector<std::string> out;
        for (const auto& one : told_) {
            EXPECT_NO_THROW(one.get<sbi_gen::StatusNotifyReqData_Nmbstf_DistSession>());
            EXPECT_EQ(one.at("reportList").at("notifyCorrelationId"), "mine");
            for (const auto& report : one.at("reportList").at("eventReportList")) {
                out.push_back(report.at("eventType"));
            }
        }
        return out;
    }
    bool told(const std::vector<std::string>& all) {
        return nf_test::wait_until_ready([&] { return events() == all; }, 10s);
    }
    json all_events() const {
        return {{"eventList",
                 {"DATA_INGEST_FAILURE",
                  "SESSION_ACTIVATED",
                  "SESSION_DEACTIVATED",
                  "DATA_INGEST_SESSION_ESTABLISHED"}},
                {"notifyUri", studio() + "/news"},
                {"notifyCorrelationId", "mine"}};
    }

    const std::string sessions_ = "https://127.0.0.1:7863/nmbstf-distsession/v1/dist-sessions";
    std::mutex mutex_;
    std::vector<std::string> asked_;
    std::vector<json> told_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server studio_;
    std::thread thread_;
    int upf_;
    std::uint16_t upf_port_ = 0;
    http2::Client client_{tls("hello-nf")};
    std::optional<nf_test::SpawnedProcess> nrf_, mbstf_;
};

const json kPush{{"objDistributionOperatingMode", "CAROUSEL"},
                 {"objAcquisitionMethod", "PUSH"},
                 {"objAcquisitionIdPush", "a.txt"}};

TEST_F(Mbstf, AProviderPushesIntoItsSessionUntilItIsOver) {
    auto wanted = session("ESTABLISHED", kPush);
    wanted["distSession"]["distSessionSubscription"] = all_events();
    const auto made = send("POST", sessions_, wanted);
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_NO_THROW(made.body.get<sbi_gen::CreateRspData_Nmbstf_DistSession>());
    EXPECT_TRUE(made.location.starts_with(sessions_ + "/")) << made.location;
    const auto& shown = made.body.at("distSession");
    EXPECT_FALSE(shown.contains("mbUpfTunAddr")) << "it is writeOnly";
    EXPECT_TRUE(shown.at("distSessionSubscription").contains("distSessionSubscUri"));
    const std::string base = shown.at("objDistributionData").at("objIngestBaseUrl");
    EXPECT_TRUE(told({"DATA_INGEST_SESSION_ESTABLISHED"}));

    EXPECT_EQ(put(base + "a.txt", "alarm of today"), 204);
    EXPECT_EQ(put(base.substr(0, base.size() - 2) + "/a.txt", "of a stranger"), 404);
    EXPECT_FALSE(is_sent("alarm of today", 5)) << "the session is not active";

    const auto state = [&](const std::string& value) {
        return send(
            "PATCH",
            made.location,
            json::array({{{"op", "replace"}, {"path", "/distSessionState"}, {"value", value}}}));
    };
    const auto active = state("ACTIVE");
    ASSERT_EQ(active.status, 200) << active.body;
    EXPECT_EQ(active.body.at("distSessionState"), "ACTIVE");
    EXPECT_TRUE(is_sent("alarm of today"));
    EXPECT_TRUE(told({"DATA_INGEST_SESSION_ESTABLISHED", "SESSION_ACTIVATED"}));
    EXPECT_EQ(send("GET", made.location).body, active.body);

    // The MBSTF starts again. The address of the provider is still good.
    mbstf_.reset();
    start_mbstf();
    EXPECT_EQ(send("GET", made.location).body, active.body);
    EXPECT_EQ(put(base + "b.txt", "after the restart"), 204);
    EXPECT_TRUE(is_sent("after the restart"));

    EXPECT_EQ(send("DELETE", made.location).status, 204);
    EXPECT_EQ(send("GET", made.location).status, 404);
    EXPECT_EQ(put(base + "a.txt", "too late"), 404);
    EXPECT_EQ(send("DELETE", made.location).status, 404);
}

TEST_F(Mbstf, GetsFilesOnlyWhereItMay) {
    const auto pull = [&](const std::string& base, const std::string& name) {
        return session("ACTIVE",
                       {{"objDistributionOperatingMode", "SINGLE"},
                        {"objAcquisitionMethod", "PULL"},
                        {"objIngestBaseUrl", base},
                        {"objAcquisitionIdsPull", {name}}});
    };
    const auto good = send("POST", sessions_, pull(studio() + "/in/", "news"));
    ASSERT_EQ(good.status, 201) << good.body;
    EXPECT_TRUE(is_sent("pulled from the studio"));
    EXPECT_EQ(send("DELETE", good.location).status, 204);

    told_.clear();
    auto big = pull(studio() + "/in/", "big");
    big["distSession"]["distSessionSubscription"] = all_events();
    const auto large = send("POST", sessions_, big);
    ASSERT_EQ(large.status, 201);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto now = events();
            return std::ranges::find(now, "DATA_INGEST_FAILURE") != now.end();
        },
        10s))
        << "one octet more than a megabyte";
    EXPECT_EQ(send("DELETE", large.location).status, 204);

    // "localhost" is the same server, but the operator did not name it.
    const auto asked = asked_.size();
    const auto bad =
        send("POST",
             sessions_,
             pull("https://localhost:" + std::to_string(studio_.local_port()) + "/in/", "news"));
    ASSERT_EQ(bad.status, 201);
    EXPECT_FALSE(is_sent("pulled from the studio", 5));
    EXPECT_EQ(asked_.size(), asked);
}

TEST_F(Mbstf, RefusesWithTheCauseOfTheStandard) {
    auto streaming = kPush;
    streaming["objDistributionOperatingMode"] = "STREAMING";
    const auto no = send("POST", sessions_, session("ACTIVE", streaming));
    EXPECT_EQ(no.status, 400) << no.body;
    EXPECT_EQ(no.cause(), "OPTIONAL_IE_INCORRECT");
    EXPECT_EQ(send("POST", sessions_, {{"distSession", json::object()}}).status, 400);

    const auto one = send("POST", sessions_, session("INACTIVE", kPush));
    ASSERT_EQ(one.status, 201);
    const auto other_id =
        send("PATCH",
             one.location,
             json::array({{{"op", "replace"}, {"path", "/distSessionId"}, {"value", "x"}}}));
    EXPECT_EQ(other_id.status, 403);
    EXPECT_EQ(other_id.cause(), "MODIFICATION_NOT_ALLOWED");
    EXPECT_EQ(
        send("PATCH", one.location, json::array({{{"op", "remove"}, {"path", "/none"}}})).status,
        400);
    ASSERT_EQ(send("POST", sessions_, session("INACTIVE", kPush)).status, 201);
    const auto third = send("POST", sessions_, session("INACTIVE", kPush));
    EXPECT_EQ(third.status, 500);
    EXPECT_EQ(third.cause(), "INSUFFICIENT_RESOURCES");

    http2::Client stranger(tls("hello-nf"));
    http2::ClientRequest without_token;
    without_token.method = "GET";
    without_token.url = one.location;
    const auto resp = stranger.send(without_token);
    ASSERT_TRUE(resp.has_value());
    EXPECT_EQ(resp->status, 401);
}

TEST_F(Mbstf, TellsWhoAskedForIt) {
    const auto one = send("POST", sessions_, session("INACTIVE", kPush));
    ASSERT_EQ(one.status, 201);
    auto wanted = all_events();
    wanted["eventList"] = {"SESSION_ACTIVATED"};
    const auto made = send("POST", one.location + "/subscriptions", {{"subscription", wanted}});
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_NO_THROW(made.body.get<sbi_gen::StatusSubscribeRspData_Nmbstf_DistSession>());
    const auto state = [&](const std::string& value) {
        return send("PATCH",
                    one.location,
                    json::array(
                        {{{"op", "replace"}, {"path", "/distSessionState"}, {"value", value}}}))
            .status;
    };
    EXPECT_EQ(state("ACTIVE"), 200);
    EXPECT_TRUE(told({"SESSION_ACTIVATED"}));
    const auto changed = send(
        "PATCH",
        made.location,
        json::array(
            {{{"op", "replace"}, {"path", "/eventList/0"}, {"value", "SESSION_DEACTIVATED"}}}));
    ASSERT_EQ(changed.status, 200) << changed.body;
    EXPECT_EQ(changed.body.at("eventList"), json::array({"SESSION_DEACTIVATED"}));
    EXPECT_EQ(state("INACTIVE"), 200);
    EXPECT_EQ(state("ACTIVE"), 200);
    EXPECT_TRUE(told({"SESSION_ACTIVATED", "SESSION_DEACTIVATED"}));
    EXPECT_EQ(send("DELETE", made.location).status, 204);
    EXPECT_EQ(send("DELETE", made.location).status, 404);
    EXPECT_EQ(state("INACTIVE"), 200);
    std::this_thread::sleep_for(1s);
    EXPECT_EQ(events().size(), 2U);
}

} // namespace
