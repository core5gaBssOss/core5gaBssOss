#include "applications.hpp"

#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <openssl/ssl.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <charconv>
#include <string_view>
#include <utility>

namespace dcsf {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using asio::ip::tcp;

constexpr std::size_t kThreads = 8;
constexpr std::size_t kMostConnections = 1000;
constexpr std::chrono::seconds kIdle{60};

std::string decoded(const std::string& text) { // RFC 3986 2.1
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        unsigned value = 0;
        if (text[i] == '%' && i + 2 < text.size() &&
            std::from_chars(text.data() + i + 1, text.data() + i + 3, value, 16).ptr ==
                text.data() + i + 3) {
            out += static_cast<char>(value);
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string escaped(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            default:
                out += c;
        }
    }
    return out;
}

} // namespace

struct Applications::Shared {
    std::function<Page(const std::string&, const std::string&)> answer;
    asio::ssl::context* tls = nullptr;
    std::atomic<std::size_t> connections{0};

    static asio::awaitable<void> talk(Shared& self, beast::ssl_stream<beast::tcp_stream>& stream) {
        boost::system::error_code failed;
        beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(15));
        co_await stream.async_handshake(asio::ssl::stream_base::server,
                                        asio::redirect_error(asio::use_awaitable, failed));
        if (failed) {
            co_return;
        }
        beast::flat_buffer buffer(32 * 1024);
        for (bool more = true; more;) {
            http::request_parser<http::string_body> parser;
            parser.header_limit(16 * 1024);
            parser.body_limit(16 * 1024);
            beast::get_lowest_layer(stream).expires_after(kIdle);
            co_await http::async_read(
                stream, buffer, parser, asio::redirect_error(asio::use_awaitable, failed));
            if (failed) {
                break;
            }
            const auto& req = parser.get();
            auto page = self.answer(std::string(req.method_string()), std::string(req.target()));
            http::response<http::string_body> resp;
            resp.result(static_cast<unsigned>(page.status));
            resp.version(req.version());
            resp.keep_alive(req.keep_alive());
            resp.set(http::field::cache_control, "no-store");
            if (!page.body.empty()) {
                resp.set(http::field::content_type, page.type);
            }
            if (page.status == 405) {
                resp.set(http::field::allow, "GET");
            }
            resp.body() = std::move(page.body);
            resp.prepare_payload();
            more = resp.keep_alive();
            beast::get_lowest_layer(stream).expires_after(kIdle);
            co_await http::async_write(stream, resp, asio::use_awaitable);
        }
        beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
        co_await stream.async_shutdown(asio::redirect_error(asio::use_awaitable, failed));
    }
    static asio::awaitable<void> serve(std::shared_ptr<Shared> self, tcp::socket socket) {
        try {
            beast::ssl_stream<beast::tcp_stream> stream(beast::tcp_stream(std::move(socket)),
                                                        *self->tls);
            co_await talk(*self, stream);
        } catch (const std::exception& e) {
            spdlog::info("dcsf: a connection of the MF ended: {}", e.what());
        }
        --self->connections;
    }
    static asio::awaitable<void> accept(std::shared_ptr<Shared> self, tcp::acceptor acceptor) {
        const auto pool = co_await asio::this_coro::executor;
        while (acceptor.is_open()) {
            boost::system::error_code failed;
            tcp::socket socket = co_await acceptor.async_accept(
                asio::make_strand(pool), asio::redirect_error(asio::use_awaitable, failed));
            if (failed) {
                asio::steady_timer pause(pool, std::chrono::milliseconds(100));
                co_await pause.async_wait(asio::redirect_error(asio::use_awaitable, failed));
                continue;
            }
            if (++self->connections > kMostConnections) {
                --self->connections;
                continue;
            }
            const auto on = socket.get_executor();
            asio::co_spawn(on, serve(self, std::move(socket)), asio::detached);
        }
    }
};

Applications::Applications(Config config, Needs needs)
    : config_(std::move(config)), needs_(std::move(needs)), tls_(asio::ssl::context::tls_server),
      shared_(std::make_shared<Shared>()), pool_(kThreads) {
    if (SSL_CTX_set_min_proto_version(tls_.native_handle(), TLS1_2_VERSION) != 1) {
        throw std::runtime_error("MDC1: TLS cannot be set up");
    }
    certificate_.use_in(tls_.native_handle());
    shared_->tls = &tls_;
    shared_->answer = [this](const std::string& method, const std::string& target) {
        return answer(method, target);
    };
    tcp::acceptor acceptor(pool_,
                           tcp::endpoint(asio::ip::make_address_v4(config_.address), config_.port));
    port_ = acceptor.local_endpoint().port();
    asio::co_spawn(pool_, Shared::accept(shared_, std::move(acceptor)), asio::detached);
}

Applications::~Applications() {
    pool_.stop();
    pool_.join();
}

std::string Applications::open(const std::string& session, const std::string& user) {
    const auto now = std::chrono::steady_clock::now();
    auto key = sbi_core::generate_uuid_v4();
    const std::scoped_lock lock(mutex_);
    std::erase_if(visitors_, [&](const auto& one) { return one.second.until <= now; });
    if (visitors_.size() >= config_.most_sessions) {
        return {};
    }
    visitors_.emplace(key, Visitor{session, user, now + config_.longest});
    return "/" + key;
}

void Applications::close(const std::string& session) {
    const std::scoped_lock lock(mutex_);
    std::erase_if(visitors_, [&](const auto& one) { return one.second.session == session; });
}

Applications::Page Applications::answer(const std::string& method, const std::string& target) {
    const Page none{.status = 404, .type = {}, .body = {}};
    const auto path = target.substr(0, target.find('?'));
    const auto slash = path.find('/', 1);
    std::string user;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = path.empty() || slash == std::string::npos
                            ? visitors_.end()
                            : visitors_.find(path.substr(1, slash - 1));
        if (it == visitors_.end() || it->second.until <= std::chrono::steady_clock::now()) {
            return none;
        }
        user = it->second.user;
    }
    if (method != "GET") {
        return {.status = 405, .type = {}, .body = {}};
    }
    const auto rights = needs_.rights(user); // asked each time: they can change during a call
    if (!rights) {
        return {.status = 503, .type = {}, .body = {}};
    }
    const auto rest = path.substr(slash);
    if (rest == "/") {
        std::string body =
            "<!DOCTYPE html><html><head><title>Applications</title></head><body><ul>";
        for (const auto& id : rights->applications) {
            body += "<li><a href=\"applications/" +
                    escaped(sbi_core::uri::encode_path_segment(id)) + "\">" + escaped(id) +
                    "</a></li>";
        }
        return {.body = body + "</ul></body></html>"};
    }
    constexpr std::string_view kOne = "/applications/";
    if (!rest.starts_with(kOne)) {
        return none;
    }
    const auto id = decoded(rest.substr(kOne.size()));
    if (!rights->all_applications && !rights->applications.contains(id)) {
        return none;
    }
    return needs_.fetch(id);
}

} // namespace dcsf
