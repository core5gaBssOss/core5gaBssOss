#pragma once

// A phone as the client of one of the operator's applications: TLS 1.3 with the key of its SIM as
// external PSK (TS 33.535 B.1.3.2.2), then HTTP/1.1.

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <openssl/ssl.h>

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace nf_test {

// No answer: status 0.
class PhoneClient {
public:
    struct Reply {
        int status = 0;
        std::string body;
        std::string type;
    };
    // `type`: the media type of what it sends.
    PhoneClient(std::string identity,
                std::vector<std::uint8_t> key,
                std::string type,
                int version = TLS1_3_VERSION)
        : identity_(std::move(identity)), key_(std::move(key)), type_(std::move(type)) {
        auto* tls = tls_.native_handle();
        SSL_CTX_set_min_proto_version(tls, version);
        SSL_CTX_set_max_proto_version(tls, version);
        SSL_CTX_set_ex_data(tls, slot(), this); // the "app data" are Asio's
        SSL_CTX_set_psk_use_session_callback(tls, offer);
    }
    PhoneClient(const PhoneClient&) = delete;
    PhoneClient& operator=(const PhoneClient&) = delete;

    // On one connection.
    std::vector<Reply> send(unsigned short port,
                            const std::vector<std::string>& bodies,
                            const std::string& type,
                            boost::beast::http::verb method = boost::beast::http::verb::post,
                            const std::string& path = "/") {
        namespace asio = boost::asio;
        namespace http = boost::beast::http;
        std::vector<Reply> out;
        try {
            asio::io_context ioc;
            asio::ssl::stream<asio::ip::tcp::socket> stream(ioc, tls_);
            stream.lowest_layer().connect({asio::ip::make_address("127.0.0.1"), port});
            stream.handshake(asio::ssl::stream_base::client);
            for (const auto& body : bodies) {
                http::request<http::string_body> req{method, path, 11};
                req.set(http::field::host, "application.operator.test");
                req.set(http::field::content_type, type);
                req.body() = body;
                req.prepare_payload();
                http::write(stream, req);
                boost::beast::flat_buffer buffer;
                http::response<http::string_body> resp;
                http::read(stream, buffer, resp);
                out.push_back({static_cast<int>(resp.result_int()),
                               resp.body(),
                               std::string(resp[http::field::content_type])});
            }
        } catch (const std::exception& e) {
            out.push_back({0, e.what(), ""});
        }
        return out;
    }
    Reply send(unsigned short port, const std::string& body) { return post(port, "/", body); }
    Reply post(unsigned short port, const std::string& path, const std::string& body) {
        return send(port, std::vector{body}, type_, boost::beast::http::verb::post, path).back();
    }

private:
    static int slot() {
        static const int index = SSL_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
        return index;
    }
    static int offer(SSL* ssl,
                     const EVP_MD*,
                     const unsigned char** id,
                     std::size_t* size,
                     SSL_SESSION** session) {
        auto* self = static_cast<PhoneClient*>(SSL_CTX_get_ex_data(SSL_get_SSL_CTX(ssl), slot()));
        const std::array<unsigned char, 2> suite{0x13, 0x01};
        *session = SSL_SESSION_new();
        SSL_SESSION_set1_master_key(*session, self->key_.data(), self->key_.size());
        SSL_SESSION_set_cipher(*session, SSL_CIPHER_find(ssl, suite.data()));
        SSL_SESSION_set_protocol_version(*session, TLS1_3_VERSION);
        *id = reinterpret_cast<const unsigned char*>(self->identity_.data());
        *size = self->identity_.size();
        return 1;
    }
    const std::string identity_;
    const std::vector<std::uint8_t> key_;
    const std::string type_;
    boost::asio::ssl::context tls_{boost::asio::ssl::context::tls_client};
};

} // namespace nf_test
