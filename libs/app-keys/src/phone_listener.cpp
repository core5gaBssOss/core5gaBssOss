#include "app_keys/phone_listener.hpp"

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <openssl/ssl.h>
#include <spdlog/spdlog.h>

#include <string_view>
#include <utility>

namespace app_keys {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using asio::ip::tcp;

constexpr std::uint32_t kLargestHeader = 8 * 1024;
constexpr std::size_t kLongestIdentity = 512;
// An external key works with the hash SHA-256 (RFC 8446 4.2.11), so with this cipher suite only.
constexpr const char* kCipherSuite = "TLS_AES_128_GCM_SHA256";
constexpr std::array<unsigned char, 2> kCipherSuiteId{0x13, 0x01};

// Of one connection, at its SSL object.
struct Phone {
    const PhoneListener::Keys* keys = nullptr;
    std::optional<PhoneContext> key;
};

int phone_index() {
    static const int index = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    return index;
}

// OpenSSL asks for each identity that the phone offers, until one is known.
int find_key(SSL* ssl, const unsigned char* identity, std::size_t size, SSL_SESSION** session) {
    *session = nullptr;
    auto* phone = static_cast<Phone*>(SSL_get_ex_data(ssl, phone_index()));
    const std::string_view text(reinterpret_cast<const char*>(identity), size);
    const auto separator = text.find(';');
    if (phone == nullptr || size > kLongestIdentity || separator == std::string_view::npos) {
        return 1; // not one of ours; also "[...]-bootstrappingrequired"
    }
    try {
        auto key = (*phone->keys)(std::string(text.substr(0, separator)),
                                  std::string(text.substr(separator + 1)));
        if (!key || key->until <= std::chrono::system_clock::now()) {
            return 1;
        }
        const std::unique_ptr<SSL_SESSION, decltype(&SSL_SESSION_free)> made(SSL_SESSION_new(),
                                                                             &SSL_SESSION_free);
        const auto* cipher = SSL_CIPHER_find(ssl, kCipherSuiteId.data());
        if (!made || cipher == nullptr ||
            SSL_SESSION_set1_master_key(made.get(), key->key.data(), key->key.size()) != 1 ||
            SSL_SESSION_set_cipher(made.get(), cipher) != 1 ||
            SSL_SESSION_set_protocol_version(made.get(), TLS1_3_VERSION) != 1) {
            return 0;
        }
        SSL_SESSION_up_ref(made.get());
        *session = made.get();
        key->id = text.substr(separator + 1);
        phone->key = std::move(key);
        return 1;
    } catch (const std::exception& e) {
        spdlog::error("the key of a phone: {}", e.what());
        return 0;
    }
}

} // namespace

struct PhoneListener::Shared {
    Config config;
    Keys keys;
    Handler handler;
    asio::ssl::context tls{asio::ssl::context::tls_server};
    std::atomic<std::size_t> connections{0};

    static asio::awaitable<void> serve(std::shared_ptr<Shared> self, tcp::socket socket);
    static asio::awaitable<void> talk(Shared& self, beast::ssl_stream<beast::tcp_stream>& stream);
    static asio::awaitable<void> accept(std::shared_ptr<Shared> self, tcp::acceptor acceptor);
};

asio::awaitable<void> PhoneListener::Shared::talk(Shared& self,
                                                  beast::ssl_stream<beast::tcp_stream>& stream) {
    Phone phone{.keys = &self.keys, .key = std::nullopt};
    SSL_set_ex_data(stream.native_handle(), phone_index(), &phone);
    boost::system::error_code failed;
    beast::get_lowest_layer(stream).expires_after(self.config.idle);
    co_await stream.async_handshake(asio::ssl::stream_base::server,
                                    asio::redirect_error(asio::use_awaitable, failed));
    if (failed || !phone.key) {
        spdlog::info("{}: a phone has no key: {}", self.config.name, failed.message());
        co_return;
    }
    if (const auto peer = beast::get_lowest_layer(stream).socket().remote_endpoint(failed);
        !failed) {
        phone.key->address = peer.address().to_string();
    }
    beast::flat_buffer buffer(kLargestHeader + 16 * 1024);
    for (bool more = true; more;) {
        http::request_parser<http::string_body> parser;
        parser.header_limit(kLargestHeader);
        parser.body_limit(self.config.largest_body);
        beast::get_lowest_layer(stream).expires_after(self.config.idle);
        co_await http::async_read(
            stream, buffer, parser, asio::redirect_error(asio::use_awaitable, failed));
        const bool too_large = failed == http::error::body_limit;
        if (failed && !too_large) {
            break; // it went away, was silent for too long, or did not speak HTTP
        }
        const auto& req = parser.get();
        const std::string type(req[http::field::content_type]);
        const bool over = phone.key->until <= std::chrono::system_clock::now();
        Reply reply;
        if (too_large) {
            reply.status = 413;
        } else if (req.method() != http::verb::post &&
                   !(self.config.put && req.method() == http::verb::put)) {
            reply.status = 405;
        } else if (!type.starts_with(self.config.media_type)) {
            reply.status = 415;
        } else if (!over) {
            phone.key->path = std::string(req.target());
            reply = self.handler(*phone.key, req.body());
        }
        if (over) {
            break; // the phone connects again, with a new key
        }
        http::response<http::string_body> resp;
        resp.result(static_cast<unsigned>(reply.status));
        resp.version(req.version());
        resp.keep_alive(req.keep_alive() && !too_large);
        if (reply.status == 405) {
            resp.set(http::field::allow, self.config.put ? "POST, PUT" : "POST");
        }
        if (reply.status == 503) {
            resp.set(http::field::retry_after, "5");
        }
        if (!reply.body.empty()) {
            resp.set(http::field::content_type, self.config.media_type);
            resp.set(http::field::cache_control, "no-store");
        }
        resp.body() = std::move(reply.body);
        resp.prepare_payload();
        more = resp.keep_alive();
        beast::get_lowest_layer(stream).expires_after(self.config.idle);
        co_await http::async_write(stream, resp, asio::use_awaitable);
    }
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
    co_await stream.async_shutdown(asio::redirect_error(asio::use_awaitable, failed));
}

asio::awaitable<void> PhoneListener::Shared::serve(std::shared_ptr<Shared> self,
                                                   tcp::socket socket) {
    try {
        beast::ssl_stream<beast::tcp_stream> stream(beast::tcp_stream(std::move(socket)),
                                                    self->tls);
        co_await talk(*self, stream);
    } catch (const std::exception& e) {
        spdlog::warn("{}: the connection of a phone ended: {}", self->config.name, e.what());
    }
    --self->connections;
}

asio::awaitable<void> PhoneListener::Shared::accept(std::shared_ptr<Shared> self,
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

PhoneListener::PhoneListener(Config config, Keys keys, Handler handler)
    : shared_(std::make_shared<Shared>()), pool_(config.threads) {
    shared_->config = std::move(config);
    shared_->keys = std::move(keys);
    shared_->handler = std::move(handler);
    auto* tls = shared_->tls.native_handle();
    if (SSL_CTX_set_min_proto_version(tls, TLS1_3_VERSION) != 1 ||
        SSL_CTX_set_ciphersuites(tls, kCipherSuite) != 1 || SSL_CTX_set_num_tickets(tls, 0) != 1) {
        throw std::runtime_error("the listener for phones: TLS cannot be set up");
    }
    // No resumption: it would outlive the key. Each connection shows a key of the SIM.
    SSL_CTX_set_session_cache_mode(tls, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_psk_find_session_callback(tls, find_key);
    tcp::acceptor acceptor(
        pool_,
        tcp::endpoint(asio::ip::make_address(shared_->config.address), shared_->config.port));
    port_ = acceptor.local_endpoint().port();
    asio::co_spawn(pool_, Shared::accept(shared_, std::move(acceptor)), asio::detached);
}

PhoneListener::~PhoneListener() {
    pool_.stop();
    pool_.join();
}

} // namespace app_keys
