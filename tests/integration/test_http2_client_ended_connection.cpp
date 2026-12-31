// ADR-1039: a peer ends the connection that a client kept, for example by a restart, just when the
// client uses it again. A GET is asked again on another connection.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using boost::asio::ip::tcp;

const sbi_core::http2::TlsConfig kTls{
    .cert_path = CERTS_DIR "/hello-nf/cert.pem",
    .key_path = CERTS_DIR "/hello-nf/key.pem",
    .ca_path = CERTS_DIR "/ca/ca.crt",
    .verify = {},
};

// Passes bytes on between client and server, and ends their connections when it is told to.
class Passage {
public:
    explicit Passage(unsigned short to) : to_(to) {
        accept();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Passage() {
        boost::asio::post(ioc_, [this] { ioc_.stop(); });
        thread_.join();
    }
    Passage(const Passage&) = delete;
    Passage& operator=(const Passage&) = delete;

    unsigned short port() const { return acceptor_.local_endpoint().port(); }
    int connections() const { return connections_; }
    // Ends the connections of now.
    void end_all() {
        const int number = connections_;
        boost::asio::post(ioc_, [this, number] {
            for (auto& weak : pairs_) {
                if (const auto pair = weak.lock(); pair && pair->number <= number) {
                    pair->close();
                }
            }
            std::erase_if(pairs_, [](const auto& weak) { return weak.expired(); });
        });
    }

private:
    struct Pair {
        explicit Pair(boost::asio::io_context& ioc) : client(ioc), server(ioc) {}
        tcp::socket client;
        tcp::socket server;
        std::array<char, 16384> up{};
        std::array<char, 16384> down{};
        int number = 0;
        void close() {
            boost::system::error_code ignored;
            client.set_option(boost::asio::socket_base::linger(true, 0), ignored); // a reset
            client.close(ignored);
            server.close(ignored);
        }
    };
    void accept() {
        auto pair = std::make_shared<Pair>(ioc_);
        acceptor_.async_accept(pair->client, [this, pair](boost::system::error_code ec) {
            if (ec) {
                return;
            }
            pair->number = ++connections_;
            pairs_.push_back(pair);
            pair->server.connect({boost::asio::ip::address_v4::loopback(), to_}, ec);
            if (!ec) {
                pair->client.set_option(tcp::no_delay(true));
                pair->server.set_option(tcp::no_delay(true));
                pass(pair, pair->client, pair->server, pair->up);
                pass(pair, pair->server, pair->client, pair->down);
            }
            accept();
        });
    }
    void pass(const std::shared_ptr<Pair>& pair,
              tcp::socket& from,
              tcp::socket& to,
              std::array<char, 16384>& buffer) {
        from.async_read_some(
            boost::asio::buffer(buffer),
            [this, pair, &from, &to, &buffer](boost::system::error_code ec, std::size_t size) {
                if (!ec) {
                    boost::asio::write(to, boost::asio::buffer(buffer.data(), size), ec);
                    if (!ec) {
                        pass(pair, from, to, buffer);
                        return;
                    }
                }
                pair->close();
            });
    }

    unsigned short to_;
    std::vector<std::weak_ptr<Pair>> pairs_;
    std::atomic<int> connections_{0};
    boost::asio::io_context ioc_;
    tcp::acceptor acceptor_{ioc_, {boost::asio::ip::address_v4::loopback(), 0}};
    std::thread thread_;
};

class EndedConnection : public testing::Test {
protected:
    void SetUp() override {
        for (const char* method : {"GET", "POST"}) {
            server_.add_route(
                method,
                "/thing",
                [](const sbi_core::http2::Request&) {
                    sbi_core::http2::Response out;
                    out.status = 200;
                    return out;
                },
                sbi_core::http2::RouteAuth::None);
        }
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
        passage_.emplace(server_.local_port());
    }
    void TearDown() override {
        passage_.reset();
        ioc_.stop();
        thread_.join();
    }
    auto ask(const std::string& method) {
        sbi_core::http2::ClientRequest request;
        request.method = method;
        request.url = "https://127.0.0.1:" + std::to_string(passage_->port()) + "/thing";
        return client_.send(request);
    }

    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_{ioc_, "127.0.0.1", 0, kTls};
    std::thread thread_;
    std::optional<Passage> passage_;
    sbi_core::http2::Client client_{kTls};
};

} // namespace

// Connections that end at any moment around a request: before it, while it is sent, while it is
// answered. libcurl repeats most of them itself, but not one whose sending failed.
TEST_F(EndedConnection, NoGetFailsWheneverItsOldConnectionEnds) {
    const auto failures = [this](const std::string& method) {
        std::map<std::string, int> out;
        for (int i = 0; i < 400; ++i) {
            if (!ask(method).has_value()) { // a connection to be ended
                ++out["the first request"];
            }
            std::thread end([this, i] {
                std::this_thread::sleep_for(std::chrono::microseconds(i));
                passage_->end_all();
            });
            if (const auto answer = ask(method); !answer.has_value()) {
                ++out[answer.error()];
            }
            end.join();
        }
        return out;
    };
    EXPECT_EQ(failures("GET"), (std::map<std::string, int>{}));
    for (const auto& [error, times] : failures("POST")) { // for comparison
        std::cout << "POST: " << times << " times " << error << "\n";
    }
}
