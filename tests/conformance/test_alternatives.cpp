// ADR-0888: the SBI client goes to another instance when the one it asks does not answer.
#include "sbi_core/alternatives.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
namespace http2 = sbi_core::http2;
namespace alternatives = sbi_core::http2::alternatives;

http2::TlsConfig tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// An instance on a port of its own that counts what it gets.
struct Instance {
    Instance() : server(io, "127.0.0.1", 0, tls()) {
        for (const auto* method : {"GET", "POST"}) {
            server.add_route(method, "/api/v1/things", [this](const http2::Request&) {
                ++requests;
                std::this_thread::sleep_for(delay.load());
                auto r = http2::Response::json(status, "{}");
                if (retry_after) {
                    r.headers.emplace("retry-after", "1");
                }
                return r;
            });
        }
        server.start();
        thread = std::thread([this] { io.run(); });
    }
    ~Instance() {
        io.stop();
        thread.join();
    }
    std::string root() const { return "https://127.0.0.1:" + std::to_string(server.local_port()); }

    std::atomic<int> requests{0}, status{200};
    std::atomic<bool> retry_after{false};
    std::atomic<std::chrono::milliseconds> delay{0ms};
    boost::asio::io_context io;
    http2::Server server;
    std::thread thread;
};

http2::ClientRequest request(const std::string& root, const std::string& method, bool key = false) {
    http2::ClientRequest r;
    r.method = method;
    r.url = root + "/api/v1/things";
    r.headers.emplace("authorization", "Bearer x");
    if (key) {
        r.headers.emplace("3gpp-Sbi-Request-Info", "idempotency-key=k1");
    }
    return r;
}

// The table is read once in a process, so there is one test with a client: ctest runs each test in
// a process of its own.
void set_table(const std::string& first, const std::string& second) {
    ::setenv("SBI_ALTERNATIVES",
             (R"([{"api_root": ")" + first + R"(", "alternatives": [")" + second +
              R"("], "answer_timeout_ms": 400}])")
                 .c_str(),
             1);
}

} // namespace

TEST(Alternatives, TheTableFindsAnInstanceByItsWholeApiRoot) {
    const alternatives::Table table(
        R"([{"api_root": "https://chf-1:7784/", "alternatives": ["https://chf-2:7784"]}])");
    const auto match = table.find("https://chf-2:7784/nchf/v1");
    ASSERT_TRUE(match);
    EXPECT_EQ(match->rest, "/nchf/v1");
    EXPECT_EQ(match->group, table.find("https://chf-1:7784/a")->group);
    EXPECT_FALSE(table.find("https://chf-1:77840/a"));
    EXPECT_FALSE(alternatives::Table("").find("https://chf-1:7784/a"));
    EXPECT_FALSE(alternatives::Table("[]").find("https://chf-1:7784/a"));
}

TEST(Alternatives, AWrongSettingIsNamed) {
    for (const auto* wrong :
         {R"({)",
          R"([{"api_root": "https://a:1"}])",
          R"([{"api_root": "http://a:1", "alternatives": []}])",
          R"([{"api_root": "https://a:1", "alternatives": ["https://a:1"]}])",
          R"([{"api_root": "https://a:1", "alternatives": [], "answer_timeout_ms": 0}])",
          R"([{"api_root": "https://a:1", "alternatives": []},
              {"api_root": "https://b:1", "alternatives": ["https://a:1"]}])"}) {
        EXPECT_THROW(alternatives::Table{wrong}, std::runtime_error) << wrong;
    }
}

TEST(Alternatives, OnlyARequestThatIsSafeToRepeatIsRepeated) {
    EXPECT_TRUE(alternatives::can_be_repeated(request("https://a", "GET")));
    EXPECT_FALSE(alternatives::can_be_repeated(request("https://a", "POST")));
    EXPECT_TRUE(alternatives::can_be_repeated(request("https://a", "POST", /*key=*/true)));
}

TEST(Alternatives, AnInstanceThatRefusesIsLeftForGood) {
    Instance second;
    std::string gone;
    {
        Instance first;
        gone = first.root();
    }
    set_table(gone, second.root());
    http2::Client client(tls());
    // No connection: even what may not be repeated goes to the other one.
    const auto r = client.send(request(gone, "POST"));
    ASSERT_TRUE(r) << r.error();
    EXPECT_EQ(r->status, 200);
    EXPECT_EQ(second.requests, 1);
    const auto table = alternatives::table();
    const auto match = table->find(gone);
    ASSERT_TRUE(match);
    EXPECT_EQ(match->group->current, 1U) << "the next request would try the dead one first";
}

TEST(Alternatives, AnInstanceThatHangsIsLeftOnlyWithWhatCanBeRepeated) {
    Instance first;
    Instance second;
    set_table(first.root(), second.root());
    http2::Client client(tls());
    client.set_timeouts(1000ms, 1500ms);
    first.delay = 2000ms;
    EXPECT_FALSE(client.send(request(first.root(), "POST")));
    EXPECT_EQ(second.requests, 0) << "it may have been done already";
    const auto start = std::chrono::steady_clock::now();
    const auto r = client.send(request(first.root(), "POST", /*key=*/true));
    ASSERT_TRUE(r) << r.error();
    EXPECT_EQ(second.requests, 1);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1400ms);
}

TEST(Alternatives, AnInstanceThatIsUnavailableIsLeftUnlessItSaysWhenToComeBack) {
    Instance first;
    Instance second;
    set_table(first.root(), second.root());
    http2::Client client(tls());
    first.status = 503;
    first.retry_after = true;
    EXPECT_EQ(client.send(request(first.root(), "GET"))->status, 503);
    EXPECT_EQ(second.requests, 0);
    first.retry_after = false;
    EXPECT_EQ(client.send(request(first.root(), "GET"))->status, 200);
    EXPECT_EQ(second.requests, 1);
}

// The one that is slow is alive; the other one is not there. Its answer is waited for.
// ADR-0889: an instance that took the connection and is gone afterwards may have had the request.
// The caller must not hear that nobody got it.
TEST(Alternatives, AnInstanceThatDiesLaterMayHaveHadTheRequest) {
    std::string gone;
    {
        Instance dead;
        gone = dead.root();
    }
    boost::asio::io_context io;
    boost::asio::ip::tcp::acceptor dying(io, {boost::asio::ip::make_address("127.0.0.1"), 0});
    const auto root = "https://127.0.0.1:" + std::to_string(dying.local_endpoint().port());
    set_table(root, gone);
    std::jthread once([&] {
        const auto connection = dying.accept();
        dying.close();
        std::this_thread::sleep_for(1s); // longer than answer_timeout_ms
    });
    http2::Client client(tls());
    const auto r = client.send(request(root, "POST", /*key=*/true));
    ASSERT_FALSE(r);
    EXPECT_FALSE(http2::Client::never_sent(r.error())) << r.error();
}

TEST(Alternatives, AfterADeadInstanceTheSlowOneIsAskedAgain) {
    std::string gone;
    {
        Instance dead;
        gone = dead.root();
    }
    Instance slow;
    set_table(slow.root(), gone);
    http2::Client client(tls());
    slow.delay = 700ms; // longer than answer_timeout_ms
    const auto r = client.send(request(slow.root(), "POST", /*key=*/true));
    ASSERT_TRUE(r) << r.error();
    EXPECT_EQ(r->status, 200);
    EXPECT_EQ(slow.requests, 2);
}
