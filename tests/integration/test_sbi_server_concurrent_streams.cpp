// ADR-0667: the SBI HTTP/2 server under concurrent streams on one TLS connection. Before the fix,
// a response submitted from the worker pool started a second async_read_some while the read loop's
// own read was pending; the overlapping reads corrupted the SSL stream and the connection dropped
// with every in-flight stream, about every hundred requests at 8 concurrent streams.
//
// libcurl's multi interface multiplexes the requests as streams of a single HTTP/2 connection, as
// a TMF/SBI consumer with a connection pool does. In-process server, ephemeral port, no NFs.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio.hpp>
#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <thread>
#include <vector>

#include "nf_config/pg_pool.hpp"

#include <gtest/gtest.h>

namespace {

sbi_core::http2::TlsConfig test_tls() {
    return sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// A server whose handler takes a little time, run by as many io_context threads as an NF uses
// (sbi_core::run_multi_threaded: one per hardware thread), so responses are submitted from the
// worker pool while the connection's read is still pending (ADR-0239).
struct RunningServer {
    boost::asio::io_context ioc;
    sbi_core::http2::Server server;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard;
    std::vector<std::thread> threads;
    RunningServer()
        : server(ioc, "127.0.0.1", 0, test_tls()), guard(boost::asio::make_work_guard(ioc)) {
        server.add_route("POST", "/echo", [](const sbi_core::http2::Request& req) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return sbi_core::http2::Response::json(201, req.body);
        });
        server.start();
        // At least 8: with 4 the race did not show on a 24-thread host; with 8 it did, 3 runs of 3.
        const unsigned int workers = std::max(8u, std::thread::hardware_concurrency());
        for (unsigned int i = 0; i < workers; ++i) {
            threads.emplace_back([this] { ioc.run(); });
        }
    }
    ~RunningServer() {
        guard.reset();
        ioc.stop();
        for (auto& t : threads) {
            t.join();
        }
    }
    unsigned short port() const { return server.local_port(); }
};

std::size_t discard(char*, std::size_t size, std::size_t nmemb, void*) {
    return size * nmemb;
}

struct Totals {
    int created = 0;
    int failed = 0;
    long connects = 0;
    int http2 = 0; // responses that came over HTTP/2
};

// `total` POSTs, at most `parallel` in flight, all on one multiplexed HTTP/2 connection.
Totals post_concurrently(unsigned short port, int total, int parallel) {
    const std::string url = "https://127.0.0.1:" + std::to_string(port) + "/echo";
    const std::string body = R"({"a":1})";
    CURLM* multi = curl_multi_init();
    curl_multi_setopt(multi, CURLMOPT_PIPELINING, CURLPIPE_MULTIPLEX);
    curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, 1L);
    curl_slist* headers = curl_slist_append(nullptr, "content-type: application/json");

    Totals totals;
    int started = 0;
    int running = 0;
    const auto start_one = [&] {
        CURL* easy = curl_easy_init();
        curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
        curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
        curl_easy_setopt(easy, CURLOPT_PIPEWAIT, 1L);
        curl_easy_setopt(easy, CURLOPT_SSLCERT, CERTS_DIR "/hello-nf/cert.pem");
        curl_easy_setopt(easy, CURLOPT_SSLKEY, CERTS_DIR "/hello-nf/key.pem");
        curl_easy_setopt(easy, CURLOPT_CAINFO, CERTS_DIR "/ca/ca.crt");
        // The lab certificate names the NF, not 127.0.0.1; the chain is still verified.
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, discard);
        curl_easy_setopt(easy, CURLOPT_TIMEOUT, 20L);
        curl_multi_add_handle(multi, easy);
        ++started;
    };
    while (started < total && started < parallel) {
        start_one();
    }
    do {
        curl_multi_perform(multi, &running);
        int queued = 0;
        while (CURLMsg* msg = curl_multi_info_read(multi, &queued)) {
            if (msg->msg != CURLMSG_DONE) {
                continue;
            }
            long code = 0;
            long connects = 0;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_RESPONSE_CODE, &code);
            curl_easy_getinfo(msg->easy_handle, CURLINFO_NUM_CONNECTS, &connects);
            totals.connects += connects;
            long version = 0;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_HTTP_VERSION, &version);
            if (version == CURL_HTTP_VERSION_2_0) {
                ++totals.http2;
            }
            if (msg->data.result == CURLE_OK && code == 201) {
                ++totals.created;
            } else {
                ++totals.failed;
            }
            curl_multi_remove_handle(multi, msg->easy_handle);
            curl_easy_cleanup(msg->easy_handle);
            if (started < total) {
                start_one();
            }
        }
        curl_multi_poll(multi, nullptr, 0, 100, nullptr);
    } while (running > 0 || started < total || totals.created + totals.failed < total);

    curl_slist_free_all(headers);
    curl_multi_cleanup(multi);
    return totals;
}

} // namespace

TEST(SbiServerConcurrentStreams, OneConnectionCarriesAllStreamsWithoutDropping) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    RunningServer server;
    // Before the fix, 2000 requests at 8 streams lost about a third and reconnected about 135
    // times (measured with curl -Z --parallel-max 8, 2026-12-04).
    const auto totals = post_concurrently(server.port(), 2000, 8);
    EXPECT_EQ(totals.http2, totals.created) << "libcurl did not multiplex over HTTP/2";
    EXPECT_EQ(totals.created, 2000);
    EXPECT_EQ(totals.failed, 0);
    EXPECT_EQ(totals.connects, 1)
        << "the client had to reconnect: the server dropped the connection";
    curl_global_cleanup();
}

// ADR-0807 finding 2 (user decision 2026-12-18): a handler that finds its connection pool exhausted
// answers 500 SYSTEM_FAILURE, the status TS 29.500 table 5.2.7.2-1 gives that cause. It was 503,
// whose causes in that table (NF_CONGESTION, NF_SERVICE_CONGESTION) are for overload control.
TEST(SbiServerBoundary, AnExhaustedPoolAnswers500SystemFailure) {
    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, "127.0.0.1", 0, test_tls());
    server.add_route(
        "GET",
        "/pool",
        [](const sbi_core::http2::Request&) -> sbi_core::http2::Response {
            throw nf_config::PoolExhaustedError("no connection freed up in time");
        },
        sbi_core::http2::RouteAuth::None);
    server.start();
    std::thread runner([&ioc] { ioc.run(); });

    sbi_core::http2::Client client(test_tls());
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = "https://127.0.0.1:" + std::to_string(server.local_port()) + "/pool";
    const auto r = client.send(req);
    ioc.stop();
    runner.join();
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(r->status, 500) << r->body;
    const auto body = nlohmann::json::parse(r->body);
    EXPECT_EQ(body.value("status", 0), 500);
    EXPECT_EQ(body.value("cause", ""), "SYSTEM_FAILURE");
}
