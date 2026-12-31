#include "app_keys/phone_caller.hpp"

#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/use_future.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <openssl/ssl.h>

#include <array>
#include <memory>
#include <stdexcept>
#include <utility>

namespace app_keys {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;

// As in phone_listener.cpp.
constexpr const char* kCipherSuite = "TLS_AES_128_GCM_SHA256";
constexpr std::array<unsigned char, 2> kCipherSuiteId{0x13, 0x01};

struct Offer {
    std::string identity;
    std::array<std::uint8_t, 32> key{};
};

int offer_index() {
    static const int index = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    return index;
}

int offer_key(SSL* ssl,
              const EVP_MD* /*hash*/,
              const unsigned char** id,
              std::size_t* size,
              SSL_SESSION** session) {
    const auto* offer = static_cast<const Offer*>(SSL_get_ex_data(ssl, offer_index()));
    std::unique_ptr<SSL_SESSION, decltype(&SSL_SESSION_free)> made(SSL_SESSION_new(),
                                                                   &SSL_SESSION_free);
    const auto* cipher = SSL_CIPHER_find(ssl, kCipherSuiteId.data());
    if (offer == nullptr || !made || cipher == nullptr ||
        SSL_SESSION_set1_master_key(made.get(), offer->key.data(), offer->key.size()) != 1 ||
        SSL_SESSION_set_cipher(made.get(), cipher) != 1 ||
        SSL_SESSION_set_protocol_version(made.get(), TLS1_3_VERSION) != 1) {
        return 0;
    }
    *id = reinterpret_cast<const unsigned char*>(offer->identity.data());
    *size = offer->identity.size();
    *session = made.release();
    return 1;
}

asio::awaitable<std::string> exchange(const PhoneCaller::Config& config,
                                      const Offer& offer,
                                      asio::ip::tcp::endpoint device,
                                      std::string path,
                                      http::verb method,
                                      std::string document) {
    asio::ssl::context tls(asio::ssl::context::tls_client);
    if (SSL_CTX_set_min_proto_version(tls.native_handle(), TLS1_3_VERSION) != 1 ||
        SSL_CTX_set_ciphersuites(tls.native_handle(), kCipherSuite) != 1) {
        throw std::runtime_error("TLS cannot be set up");
    }
    SSL_CTX_set_psk_use_session_callback(tls.native_handle(), offer_key);
    beast::ssl_stream<beast::tcp_stream> stream(co_await asio::this_coro::executor, tls);
    SSL_set_ex_data(stream.native_handle(), offer_index(), const_cast<Offer*>(&offer));
    beast::get_lowest_layer(stream).expires_after(config.timeout); // for all of it
    co_await beast::get_lowest_layer(stream).async_connect(device, asio::use_awaitable);
    co_await stream.async_handshake(asio::ssl::stream_base::client, asio::use_awaitable);
    // A server may leave the key aside and show a certificate instead, which nobody checks here.
    if (SSL_session_reused(stream.native_handle()) != 1) {
        throw std::runtime_error("the device did not take the key");
    }
    http::request<http::string_body> req{method, path, 11};
    const auto address = device.address();
    req.set(http::field::host,
            address.is_v6() ? "[" + address.to_string() + "]" : address.to_string());
    req.set(http::field::content_type, config.media_type);
    req.keep_alive(false);
    req.body() = std::move(document);
    req.prepare_payload();
    co_await http::async_write(stream, req, asio::use_awaitable);
    beast::flat_buffer buffer(config.largest_body + 16 * 1024);
    http::response_parser<http::string_body> parser;
    parser.body_limit(config.largest_body);
    co_await http::async_read(stream, buffer, parser, asio::use_awaitable);
    if (parser.get().result() != http::status::ok) {
        throw std::runtime_error("HTTP " + std::to_string(parser.get().result_int()));
    }
    co_return std::move(parser.get().body());
}

} // namespace

PhoneCaller::PhoneCaller(Config config) : config_(std::move(config)) {}

tl::expected<std::string, std::string>
PhoneCaller::post(const PhoneContext& phone, const std::string& document, Method method) const {
    try {
        const Offer offer{.identity = config_.name_space + ";" + phone.id, .key = phone.key};
        asio::io_context ioc;
        auto answer =
            asio::co_spawn(ioc,
                           exchange(config_,
                                    offer,
                                    {asio::ip::make_address(phone.address),
                                     phone.port == 0 ? config_.port : phone.port},
                                    phone.path.empty() ? "/" : phone.path,
                                    method == Method::Put ? http::verb::put : http::verb::post,
                                    document),
                           asio::use_future);
        ioc.run();
        return answer.get();
    } catch (const std::exception& e) {
        return tl::make_unexpected(std::string(e.what()));
    }
}

} // namespace app_keys
