// ADR-1054: what the CHF does when its connection to the balance system breaks.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "balance_request.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
namespace http2 = sbi_core::http2;
using boost::asio::ip::tcp;

http2::TlsConfig tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

struct Balance {
    Balance() : server(io, "127.0.0.1", 0, tls()) {
        server.add_route("GET", "/bucket", [this](const http2::Request&) {
            ++requests;
            std::this_thread::sleep_for(delay.load());
            return http2::Response::json(status, "[]");
        });
        server.start();
        thread = std::thread([this] { io.run(); });
    }
    ~Balance() {
        io.stop();
        thread.join();
    }

    std::atomic<int> requests{0}, status{200};
    std::atomic<std::chrono::milliseconds> delay{0ms};
    boost::asio::io_context io;
    http2::Server server;
    std::thread thread;
};

// Between the two. It ends the first `cuts` connections in place of the answer to a request, which
// the server has carried out by then.
class Cable {
public:
    Cable(Balance& balance, int cuts)
        : balance_(balance), cuts_(cuts),
          acceptor_(io_, {boost::asio::ip::address_v4::loopback(), 0}) {
        thread_ = std::thread([this] { serve(); });
    }
    ~Cable() {
        stop_ = true;
        boost::system::error_code ec;
        tcp::socket wake(io_);
        wake.connect(acceptor_.local_endpoint(), ec);
        thread_.join();
    }
    std::string url() const {
        return "https://127.0.0.1:" + std::to_string(acceptor_.local_endpoint().port()) + "/bucket";
    }

private:
    void serve() {
        std::vector<std::thread> pumps;
        std::vector<std::shared_ptr<tcp::socket>> open;
        while (true) {
            auto client = std::make_shared<tcp::socket>(io_);
            acceptor_.accept(*client);
            if (stop_) {
                break;
            }
            auto server = std::make_shared<tcp::socket>(io_);
            server->connect(
                {boost::asio::ip::address_v4::loopback(), balance_.server.local_port()});
            open.push_back(client);
            open.push_back(server);
            const int before = balance_.requests;
            const bool cut = cuts_-- > 0;
            pumps.emplace_back([client, server] { pump(*client, *server, [] { return false; }); });
            pumps.emplace_back([this, client, server, before, cut] {
                pump(*server, *client, [&] { return cut && balance_.requests > before; });
            });
        }
        for (auto& socket : open) {
            end(*socket);
        }
        for (auto& p : pumps) {
            p.join();
        }
    }
    static void end(tcp::socket& socket) {
        boost::system::error_code ec;
        socket.shutdown(tcp::socket::shutdown_both, ec);
    }
    template <typename Cut> static void pump(tcp::socket& from, tcp::socket& to, Cut cut) {
        std::array<char, 16384> data{};
        boost::system::error_code ec;
        while (true) {
            const auto n = from.read_some(boost::asio::buffer(data), ec);
            if (ec || cut()) {
                break;
            }
            boost::asio::write(to, boost::asio::buffer(data, n), ec);
            if (ec) {
                break;
            }
        }
        end(from);
        end(to);
    }

    Balance& balance_;
    int cuts_;
    boost::asio::io_context io_;
    tcp::acceptor acceptor_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

http2::ClientRequest question(const std::string& url) {
    http2::ClientRequest req;
    req.method = "GET";
    req.url = url;
    return req;
}

TEST(ChfBalanceRequest, OneWhoseConnectionBreaksIsSentOnceMore) {
    Balance balance;
    Cable cable(balance, 2);
    http2::Client client(tls());
    // Without the repetition there is no answer.
    const auto plain = client.send(question(cable.url()));
    ASSERT_FALSE(plain.has_value());
    EXPECT_FALSE(http2::Client::timed_out(plain.error())) << plain.error();
    EXPECT_EQ(balance.requests, 1);

    const auto answer = chf::ask_balance(client, question(cable.url()));
    ASSERT_TRUE(answer.has_value()) << answer.error();
    EXPECT_EQ(answer->status, 200);
    EXPECT_EQ(balance.requests, 3);
}

TEST(ChfBalanceRequest, OnlyOnce) {
    Balance balance;
    Cable cable(balance, 100);
    http2::Client client(tls());
    EXPECT_FALSE(chf::ask_balance(client, question(cable.url())).has_value());
    EXPECT_EQ(balance.requests, 2);
}

TEST(ChfBalanceRequest, OneThatTimedOutOrFailedIsNot) {
    Balance balance;
    Cable cable(balance, 0);
    http2::Client client(tls());
    balance.status = 500;
    const auto failed = chf::ask_balance(client, question(cable.url()));
    ASSERT_TRUE(failed.has_value());
    EXPECT_EQ(failed->status, 500);
    EXPECT_EQ(balance.requests, 1);

    balance.delay = 1500ms;
    auto req = question(cable.url());
    req.timeout = 300ms;
    const auto late = chf::ask_balance(client, req);
    ASSERT_FALSE(late.has_value());
    EXPECT_TRUE(http2::Client::timed_out(late.error())) << late.error();
    EXPECT_EQ(balance.requests, 2);
}

} // namespace
