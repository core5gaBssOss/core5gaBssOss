#include "mm1_listener.hpp"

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

#include <cstdint>
#include <utility>

namespace mmsc {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using asio::ip::tcp;

constexpr std::uint32_t kLargestHeader = 8 * 1024;
constexpr const char* kMediaType = "application/vnd.wap.mms-message";

} // namespace

struct Mm1Listener::Shared {
    Config config;
    Service* service = nullptr;
    std::atomic<std::size_t> connections{0};

    static asio::awaitable<void> serve(std::shared_ptr<Shared> self, tcp::socket socket);
    static asio::awaitable<void> accept(std::shared_ptr<Shared> self, tcp::acceptor acceptor);
};

asio::awaitable<void> Mm1Listener::Shared::serve(std::shared_ptr<Shared> self, tcp::socket socket) {
    beast::tcp_stream stream(std::move(socket));
    beast::flat_buffer buffer(kLargestHeader + 16 * 1024);
    Answer answer;
    // The service hears exactly once whether its answer went out, also when this is torn down.
    const auto tell = [&answer](bool sent) {
        if (auto after = std::exchange(answer.after, {})) {
            after(sent);
        }
    };
    try {
        const auto phone = stream.socket().remote_endpoint().address().to_string();
        for (bool more = true; more;) {
            http::request_parser<http::vector_body<std::uint8_t>> parser;
            parser.header_limit(kLargestHeader);
            parser.body_limit(self->config.largest_body);
            stream.expires_after(self->config.idle);
            boost::system::error_code failed;
            co_await http::async_read(
                stream, buffer, parser, asio::redirect_error(asio::use_awaitable, failed));
            const bool too_large = failed == http::error::body_limit;
            if (failed && !too_large) {
                break; // it went away, was silent for too long, or did not speak HTTP
            }
            const auto& req = parser.get();
            const std::string type(req[http::field::content_type]);
            if (too_large) {
                answer = {.status = 413, .pdu = {}, .after = {}};
            } else if (req.method() == http::verb::get) {
                answer = self->service->get(phone, std::string(req.target()));
            } else if (req.method() != http::verb::post) {
                answer = {.status = 405, .pdu = {}, .after = {}};
            } else if (!type.starts_with(kMediaType)) {
                answer = {.status = 415, .pdu = {}, .after = {}};
            } else {
                answer = self->service->post(phone, req.body());
            }
            http::response<http::vector_body<std::uint8_t>> resp;
            resp.result(static_cast<unsigned>(answer.status));
            resp.version(req.version());
            resp.keep_alive(req.keep_alive() && !too_large);
            if (answer.status == 405) {
                resp.set(http::field::allow, "GET, POST");
            }
            if (!answer.pdu.empty()) {
                resp.set(http::field::content_type, kMediaType);
                resp.set(http::field::cache_control, "no-store");
            }
            resp.body() = std::move(answer.pdu);
            resp.prepare_payload();
            more = resp.keep_alive();
            stream.expires_after(self->config.idle);
            co_await http::async_write(stream, resp, asio::use_awaitable);
            tell(true);
        }
        boost::system::error_code ignored;
        stream.socket().shutdown(tcp::socket::shutdown_both, ignored);
    } catch (const std::exception& e) {
        spdlog::warn("mmsc: a connection on MM1 ended: {}", e.what());
    }
    tell(false);
    --self->connections;
}

asio::awaitable<void> Mm1Listener::Shared::accept(std::shared_ptr<Shared> self,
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

Mm1Listener::Mm1Listener(Config config, Service& service)
    : shared_(std::make_shared<Shared>()), pool_(config.threads) {
    shared_->config = std::move(config);
    shared_->service = &service;
    tcp::acceptor acceptor(
        pool_,
        tcp::endpoint(asio::ip::make_address(shared_->config.address), shared_->config.port));
    port_ = acceptor.local_endpoint().port();
    asio::co_spawn(pool_, Shared::accept(shared_, std::move(acceptor)), asio::detached);
}

Mm1Listener::~Mm1Listener() {
    pool_.stop();
    pool_.join();
}

} // namespace mmsc
