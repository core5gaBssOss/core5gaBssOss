#include "dns_server.hpp"

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/ip/v6_only.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>
#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <utility>

namespace easdf {

namespace asio = boost::asio;
using asio::ip::tcp;
using asio::ip::udp;

struct DnsServer::Shared {
    asio::io_context& ioc;
    Config config;
    Query query;
    unsigned short port = 0;
    std::vector<std::shared_ptr<udp::socket>> sockets;
    std::vector<std::shared_ptr<tcp::acceptor>> acceptors;
    std::atomic<std::size_t> questions{0};
    std::atomic<std::size_t> connections{0};

    // Servers that did not answer lately are asked last.
    std::mutex mutex;
    std::map<std::pair<Bytes, unsigned short>, std::chrono::steady_clock::time_point> silent;
    void remember(const DnsServerAddress& server, bool answered) {
        const std::lock_guard lock(mutex);
        if (answered) {
            silent.erase({server.address, server.port});
        } else if (silent.size() < 1000) {
            silent[{server.address, server.port}] =
                std::chrono::steady_clock::now() + std::chrono::seconds(30);
        }
    }
    void order(std::vector<DnsServerAddress>& servers) {
        const std::lock_guard lock(mutex);
        const auto now = std::chrono::steady_clock::now();
        std::erase_if(silent, [&](const auto& one) { return one.second <= now; });
        std::ranges::stable_partition(servers, [&](const DnsServerAddress& server) {
            return !silent.contains({server.address, server.port});
        });
    }
};

namespace {

using SharedPtr = std::shared_ptr<DnsServer::Shared>;

constexpr std::size_t kLargestUdp = 4096;

asio::ip::address address_from(const Bytes& address) {
    if (address.size() == 4) {
        asio::ip::address_v4::bytes_type out{};
        std::ranges::copy(address, out.begin());
        return asio::ip::address_v4(out);
    }
    asio::ip::address_v6::bytes_type out{};
    std::copy_n(address.begin(), std::min(address.size(), out.size()), out.begin());
    return asio::ip::address_v6(out);
}

Bytes bytes_of(const asio::ip::address& address) {
    if (address.is_v4()) {
        const auto out = address.to_v4().to_bytes();
        return {out.begin(), out.end()};
    }
    const auto out = address.to_v6().to_bytes();
    return {out.begin(), out.end()};
}

asio::awaitable<void> wait(std::chrono::milliseconds time) {
    asio::steady_timer timer(co_await asio::this_coro::executor, time);
    co_await timer.async_wait(asio::use_awaitable);
}

// Closes the socket when the time is over, so that whatever waits for it fails. Lives on the strand
// of the socket. Not `||` of Asio's awaitable_operators: with GCC 15 a coroutine that is destroyed
// while it waits there also destroys a result that was never made, and the program crashes at its
// end.
template <class Socket> class Deadline {
public:
    Deadline(Socket& socket, std::chrono::milliseconds time)
        : state_(
              std::make_shared<State>(asio::steady_timer(socket.get_executor(), time), &socket)) {
        state_->timer.async_wait([state = state_](const boost::system::error_code& cancelled) {
            if (!cancelled && state->socket != nullptr) {
                boost::system::error_code ignored;
                state->socket->close(ignored);
            }
        });
    }
    ~Deadline() {
        state_->socket = nullptr;
        state_->timer.cancel();
    }
    Deadline(const Deadline&) = delete;
    Deadline& operator=(const Deadline&) = delete;
    Deadline(Deadline&&) = delete;
    Deadline& operator=(Deadline&&) = delete;

private:
    struct State {
        asio::steady_timer timer;
        Socket* socket;
    };
    std::shared_ptr<State> state_;
};

// Runs on the strand of the socket.
asio::awaitable<void> serve_udp(SharedPtr shared, std::shared_ptr<udp::socket> socket) {
    while (socket->is_open()) {
        Bytes packet(kLargestUdp);
        udp::endpoint from;
        boost::system::error_code failed;
        const auto size = co_await socket->async_receive_from(
            asio::buffer(packet), from, asio::redirect_error(asio::use_awaitable, failed));
        if (failed) {
            continue; // an ICMP message about an earlier answer, for one
        }
        packet.resize(size);
        auto answer = [socket, from, packet](const Bytes& out) {
            asio::post(socket->get_executor(), [socket, from, out = for_udp(packet, out)] {
                boost::system::error_code ignored;
                socket->send_to(asio::buffer(out), from, 0, ignored);
            });
        };
        // Not on the strand: the next phone does not wait.
        asio::post(shared->ioc,
                   [shared,
                    source = bytes_of(from.address()),
                    packet = std::move(packet),
                    answer = std::move(answer)] { shared->query(source, packet, answer); });
    }
}

asio::awaitable<std::optional<Bytes>> read_tcp(tcp::socket& socket) {
    std::array<std::uint8_t, 2> length{};
    co_await asio::async_read(socket, asio::buffer(length), asio::use_awaitable);
    Bytes out(static_cast<std::size_t>(length[0]) << 8 | length[1]);
    if (out.empty()) {
        co_return std::nullopt;
    }
    co_await asio::async_read(socket, asio::buffer(out), asio::use_awaitable);
    co_return out;
}

asio::awaitable<void> write_tcp(tcp::socket& socket, const Bytes& packet) {
    Bytes out{static_cast<std::uint8_t>(packet.size() >> 8),
              static_cast<std::uint8_t>(packet.size())};
    out.insert(out.end(), packet.begin(), packet.end());
    co_await asio::async_write(socket, asio::buffer(out), asio::use_awaitable);
}

// One question after the other of a phone. An error or the end of the time ends it with an
// exception.
asio::awaitable<void> converse(SharedPtr shared, tcp::socket socket) {
    const auto executor = co_await asio::this_coro::executor;
    boost::system::error_code failed;
    const auto source = bytes_of(socket.remote_endpoint(failed).address());
    while (!failed) {
        std::optional<Bytes> got;
        {
            const Deadline deadline(socket, shared->config.idle);
            got = co_await read_tcp(socket);
        }
        if (!got.has_value()) {
            co_return;
        }
        struct Waiting {
            asio::steady_timer timer;
            Bytes answer;
        };
        // No answer at all is possible (DISCARD): then the connection ends.
        auto waiting =
            std::make_shared<Waiting>(asio::steady_timer(executor, shared->config.idle), Bytes{});
        shared->query(source, *got, [waiting, executor](const Bytes& answer) {
            asio::post(executor, [waiting, answer] {
                waiting->answer = answer;
                waiting->timer.cancel();
            });
        });
        boost::system::error_code cancelled;
        co_await waiting->timer.async_wait(asio::redirect_error(asio::use_awaitable, cancelled));
        if (waiting->answer.empty()) {
            co_return;
        }
        const Deadline deadline(socket, shared->config.idle);
        co_await write_tcp(socket, waiting->answer);
    }
}

asio::awaitable<void> serve_tcp(SharedPtr shared, std::shared_ptr<tcp::acceptor> acceptor) {
    while (acceptor->is_open()) {
        boost::system::error_code failed;
        const auto strand = asio::make_strand(shared->ioc);
        tcp::socket socket = co_await acceptor->async_accept(
            strand, asio::redirect_error(asio::use_awaitable, failed));
        if (failed) {
            co_await wait(std::chrono::milliseconds(100)); // out of descriptors, for one
            continue;
        }
        if (++shared->connections > shared->config.most_connections) {
            --shared->connections;
            continue; // the socket closes
        }
        asio::co_spawn(strand,
                       converse(shared, std::move(socket)),
                       [shared](const std::exception_ptr&) { --shared->connections; });
    }
}

bool answers(const DnsMessage& asked, const std::optional<DnsMessage>& got) {
    return got.has_value() && got->response && got->id == asked.id && got->name == asked.name &&
           got->type == asked.type;
}

// Both give an empty one at an error and at the end of the time.
asio::awaitable<Bytes> ask_udp(udp::endpoint server,
                               const Bytes& query,
                               const DnsMessage& asked,
                               std::chrono::milliseconds time) {
    try {
        // A socket and so a port of its own for each question, against forged answers (RFC 5452).
        udp::socket socket(co_await asio::this_coro::executor);
        const Deadline deadline(socket, time);
        co_await socket.async_connect(server, asio::use_awaitable);
        co_await socket.async_send(asio::buffer(query), asio::use_awaitable);
        while (true) {
            Bytes out(kLargestUdp);
            out.resize(co_await socket.async_receive(asio::buffer(out), asio::use_awaitable));
            if (answers(asked, parse(out))) {
                co_return out;
            }
        }
    } catch (const boost::system::system_error&) {
        co_return Bytes{};
    }
}

asio::awaitable<Bytes> ask_tcp(tcp::endpoint server,
                               const Bytes& query,
                               const DnsMessage& asked,
                               std::chrono::milliseconds time) {
    try {
        tcp::socket socket(co_await asio::this_coro::executor);
        const Deadline deadline(socket, time);
        co_await socket.async_connect(server, asio::use_awaitable);
        co_await write_tcp(socket, query);
        auto out = co_await read_tcp(socket);
        if (out.has_value() && answers(asked, parse(*out))) {
            co_return std::move(*out);
        }
    } catch (const boost::system::system_error& e) {
        spdlog::debug("easdf: DNS over TCP: {}", e.what());
    }
    co_return Bytes{};
}

asio::awaitable<void> ask_all(SharedPtr shared,
                              std::vector<DnsServerAddress> servers,
                              Bytes query,
                              DnsMessage asked,
                              std::uint16_t id_of_phone,
                              DnsServer::Answered answered) {
    for (const auto& server : servers) {
        const auto address = address_from(server.address);
        const auto time = shared->config.timeout;
        Bytes out = co_await ask_udp({address, server.port}, query, asked, time);
        if (!out.empty() && (out[2] & 0x02) != 0) { // TC: the whole answer is there over TCP
            out = co_await ask_tcp({address, server.port}, query, asked, time);
        }
        shared->remember(server, !out.empty());
        if (!out.empty()) {
            set_id(out, id_of_phone);
            --shared->questions;
            answered(out, server.address);
            co_return;
        }
        spdlog::warn("easdf: DNS server {} did not answer", address.to_string());
    }
    --shared->questions;
    answered(std::nullopt, {});
}

} // namespace

DnsServer::DnsServer(asio::io_context& ioc, Config config, Query query)
    : shared_(std::make_shared<Shared>(ioc, std::move(config), std::move(query))) {
    shared_->port = shared_->config.port;
    for (const auto& text : shared_->config.listen) {
        const auto address = asio::ip::make_address(text);
        const auto strand = asio::make_strand(ioc);
        auto acceptor = std::make_shared<tcp::acceptor>(strand);
        const tcp::endpoint at(address, shared_->port);
        acceptor->open(at.protocol());
        acceptor->set_option(tcp::acceptor::reuse_address(true));
        if (address.is_v6()) {
            acceptor->set_option(asio::ip::v6_only(true));
        }
        acceptor->bind(at);
        acceptor->listen();
        shared_->port = acceptor->local_endpoint().port(); // 0 in the settings: any
        auto socket = std::make_shared<udp::socket>(strand);
        const udp::endpoint same(address, shared_->port);
        socket->open(same.protocol());
        if (address.is_v6()) {
            socket->set_option(asio::ip::v6_only(true));
        }
        socket->bind(same);
        shared_->sockets.push_back(socket);
        shared_->acceptors.push_back(acceptor);
        asio::co_spawn(strand, serve_udp(shared_, socket), asio::detached);
        asio::co_spawn(strand, serve_tcp(shared_, acceptor), asio::detached);
    }
}

DnsServer::~DnsServer() {
    for (const auto& socket : shared_->sockets) {
        asio::post(socket->get_executor(), [socket] {
            boost::system::error_code ignored;
            socket->close(ignored);
        });
    }
    for (const auto& acceptor : shared_->acceptors) {
        asio::post(acceptor->get_executor(), [acceptor] {
            boost::system::error_code ignored;
            acceptor->close(ignored);
        });
    }
}

unsigned short DnsServer::port() const {
    return shared_->port;
}

void DnsServer::ask(const std::vector<Bytes>& servers, const Bytes& query, Answered answered) {
    std::vector<DnsServerAddress> to;
    for (const auto& server : servers) {
        to.push_back({.address = server, .port = shared_->config.server_port});
    }
    if (to.empty()) {
        to = shared_->config.servers;
    }
    shared_->order(to);
    auto asked = parse(query);
    if (!asked.has_value() || ++shared_->questions > shared_->config.most_questions) {
        if (asked.has_value()) {
            --shared_->questions;
        }
        answered(std::nullopt, {});
        return;
    }
    Bytes packet = query;
    const auto id_of_phone = asked->id;
    std::array<std::uint8_t, 2> random{};
    if (RAND_bytes(random.data(), random.size()) != 1) {
        --shared_->questions;
        answered(std::nullopt, {});
        return;
    }
    asked->id = static_cast<std::uint16_t>(random[0] << 8 | random[1]);
    set_id(packet, asked->id);
    asio::co_spawn(asio::make_strand(shared_->ioc),
                   ask_all(shared_,
                           std::move(to),
                           std::move(packet),
                           std::move(*asked),
                           id_of_phone,
                           std::move(answered)),
                   asio::detached);
}

} // namespace easdf
