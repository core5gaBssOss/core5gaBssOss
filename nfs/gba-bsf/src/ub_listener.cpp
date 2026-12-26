#include "ub_listener.hpp"

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <spdlog/spdlog.h>

#include <utility>

namespace gba_bsf {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using asio::ip::tcp;

constexpr std::uint32_t kLargestHeader = 8 * 1024;
constexpr std::uint64_t kLargestBody = 4 * 1024;

} // namespace

struct UbListener::Shared {
    Config config;
    Handler handler;
    std::atomic<std::size_t> connections{0};

    static asio::awaitable<void> serve(std::shared_ptr<Shared> self, tcp::socket socket);
    static asio::awaitable<void> accept(std::shared_ptr<Shared> self, tcp::acceptor acceptor);
};

asio::awaitable<void> UbListener::Shared::serve(std::shared_ptr<Shared> self, tcp::socket socket) {
    beast::tcp_stream stream(std::move(socket));
    beast::flat_buffer buffer(kLargestHeader + kLargestBody);
    try {
        for (bool more = true; more;) {
            http::request_parser<http::string_body> parser;
            parser.header_limit(kLargestHeader);
            parser.body_limit(kLargestBody);
            stream.expires_after(self->config.idle);
            boost::system::error_code failed;
            co_await http::async_read(
                stream, buffer, parser, asio::redirect_error(asio::use_awaitable, failed));
            if (failed) {
                break; // it went away, was silent for too long, or did not speak HTTP
            }
            const auto& req = parser.get();
            const auto field = [&](http::field name) { return std::string(req[name]); };
            const auto answer = self->handler({.method = std::string(req.method_string()),
                                               .target = std::string(req.target()),
                                               .authorization = field(http::field::authorization),
                                               .user_agent = field(http::field::user_agent),
                                               .body = req.body()});
            http::response<http::string_body> resp;
            resp.result(answer.status);
            resp.version(req.version());
            resp.keep_alive(req.keep_alive());
            for (const auto& [name, value] : answer.headers) {
                resp.insert(name, value);
            }
            resp.body() = answer.body;
            resp.prepare_payload();
            more = resp.keep_alive();
            stream.expires_after(self->config.idle);
            co_await http::async_write(stream, resp, asio::use_awaitable);
        }
        boost::system::error_code ignored;
        stream.socket().shutdown(tcp::socket::shutdown_both, ignored);
    } catch (const std::exception& e) {
        spdlog::warn("gba-bsf: a connection on Ub ended: {}", e.what());
    }
    --self->connections;
}

asio::awaitable<void> UbListener::Shared::accept(std::shared_ptr<Shared> self,
                                                 tcp::acceptor acceptor) {
    const auto pool = co_await asio::this_coro::executor;
    while (acceptor.is_open()) {
        boost::system::error_code failed;
        tcp::socket socket = co_await acceptor.async_accept(
            asio::make_strand(pool), asio::redirect_error(asio::use_awaitable, failed));
        if (failed) {
            // Out of descriptors, for one: wait, do not spin.
            asio::steady_timer pause(pool, std::chrono::milliseconds(100));
            co_await pause.async_wait(asio::redirect_error(asio::use_awaitable, failed));
            continue;
        }
        if (++self->connections > self->config.most_connections) {
            --self->connections;
            continue; // the socket closes
        }
        const auto on = socket.get_executor();
        asio::co_spawn(on, serve(self, std::move(socket)), asio::detached);
    }
}

UbListener::UbListener(Config config, Handler handler)
    : shared_(std::make_shared<Shared>()), pool_(config.threads) {
    shared_->config = std::move(config);
    shared_->handler = std::move(handler);
    tcp::acceptor acceptor(
        pool_,
        tcp::endpoint(asio::ip::make_address(shared_->config.address), shared_->config.port));
    port_ = acceptor.local_endpoint().port();
    asio::co_spawn(pool_, Shared::accept(shared_, std::move(acceptor)), asio::detached);
}

UbListener::~UbListener() {
    pool_.stop();
    pool_.join();
}

} // namespace gba_bsf
