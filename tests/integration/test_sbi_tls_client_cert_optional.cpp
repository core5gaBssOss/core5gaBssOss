// ADR-0794: TlsConfig::require_client_cert. The default (true) must keep rejecting a TLS client
// that presents no certificate (ADR-0011); false -- the CAPIF core function's onboarding listener,
// TS 29.222 10.2 -- must let it in with server-authenticated TLS.
#include "sbi_core/http2_server.hpp"

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>

#include <array>
#include <string>
#include <string_view>
#include <thread>

#include <gtest/gtest.h>

namespace {

sbi_core::http2::TlsConfig test_tls(bool require_client_cert) {
    sbi_core::http2::TlsConfig t{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
        .verify = {},
    };
    t.require_client_cert = require_client_cert;
    return t;
}

struct RunningServer {
    boost::asio::io_context ioc;
    sbi_core::http2::Server server;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard;
    std::thread thread;
    explicit RunningServer(bool require_client_cert)
        : server(ioc, "127.0.0.1", 0, test_tls(require_client_cert)),
          guard(boost::asio::make_work_guard(ioc)) {
        server.start();
        thread = std::thread([this] { ioc.run(); });
    }
    ~RunningServer() {
        guard.reset();
        ioc.stop();
        thread.join();
    }
    RunningServer(const RunningServer&) = delete;
    RunningServer& operator=(const RunningServer&) = delete;
    unsigned short port() const { return server.local_port(); }
};

// A TLS 1.3 client that verifies the server but presents NO certificate. It completes the
// handshake, sends the HTTP/2 connection preface and an empty SETTINGS frame, and reads. In TLS
// 1.3 the server judges the client's (empty) Certificate after the client's handshake has
// finished, so a refusal shows as a failed read (the server's alert), not a failed handshake.
// Returns true when the server answered with HTTP/2 bytes (its SETTINGS frame).
bool certless_client_gets_an_http2_answer(unsigned short port) {
    namespace ssl = boost::asio::ssl;
    boost::asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    ctx.load_verify_file(CERTS_DIR "/ca/ca.crt");
    ctx.set_verify_mode(ssl::verify_peer);
    ssl::stream<boost::asio::ip::tcp::socket> s(ioc, ctx);
    static constexpr std::array<unsigned char, 3> kAlpn{2, 'h', '2'};
    SSL_set_alpn_protos(s.native_handle(), kAlpn.data(), static_cast<unsigned>(kAlpn.size()));
    boost::system::error_code ec;
    s.lowest_layer().connect({boost::asio::ip::make_address("127.0.0.1"), port}, ec);
    if (ec) {
        return false;
    }
    s.handshake(ssl::stream_base::client, ec);
    if (ec) {
        return false;
    }
    // RFC 9113 3.4: the client preface, then a SETTINGS frame (length 0, type 4, flags 0, stream
    // 0).
    std::string preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    preface.append(std::string_view("\x00\x00\x00\x04\x00\x00\x00\x00\x00", 9));
    boost::asio::write(s, boost::asio::buffer(preface), ec);
    if (ec) {
        return false;
    }
    std::array<unsigned char, 9> frame{};
    boost::asio::read(s, boost::asio::buffer(frame), ec);
    // The server's first frame is its SETTINGS frame (type 0x4 at offset 3).
    return !ec && frame[3] == 0x4;
}

} // namespace

TEST(SbiTlsClientCertOptional, DefaultStillRejectsAClientWithoutACertificate) {
    RunningServer srv(true);
    EXPECT_FALSE(certless_client_gets_an_http2_answer(srv.port()));
}

TEST(SbiTlsClientCertOptional, OptOutServesAClientWithoutACertificate) {
    RunningServer srv(false);
    EXPECT_TRUE(certless_client_gets_an_http2_answer(srv.port()));
}

TEST(SbiTlsClientCertOptional, DefaultIsTrue) {
    EXPECT_TRUE(sbi_core::http2::TlsConfig{}.require_client_cert);
}
