#pragma once
// A provider domain's functions and an API invoker as clients of a real CCF: keys, certificates the
// CCF issues, credentials of the lab issuer.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/jwt.hpp"

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <nlohmann/json.hpp>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <unistd.h>

#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace capif_test {

using nlohmann::json;
namespace http2 = sbi_core::http2;

inline constexpr const char* kOnboard =
    "https://127.0.0.1:7827/api-invoker-management/v1/onboardedInvokers";
inline constexpr const char* kInvokers =
    "https://127.0.0.1:7826/api-invoker-management/v1/onboardedInvokers";
inline constexpr const char* kRegistrations =
    "https://127.0.0.1:7826/api-provider-management/v1/registrations";
inline constexpr const char* kPublished = "https://127.0.0.1:7826/published-apis/v1";
inline constexpr const char* kDiscover = "https://127.0.0.1:7826/service-apis/v1/allServiceAPIs";
inline constexpr const char* kCcfId = "capif-ccf-lab";             // config/capif.json ccf_id
inline constexpr const char* kIss = "capif-lab-credential-issuer"; // its credential_issuers[0]

struct PkeyFree {
    void operator()(EVP_PKEY* k) const { EVP_PKEY_free(k); }
};
struct BioFree {
    void operator()(BIO* b) const { BIO_free(b); }
};
struct X509Free {
    void operator()(X509* c) const { X509_free(c); }
};

inline std::string bio_string(BIO* bio) {
    char* data = nullptr;
    const long len = BIO_get_mem_data(bio, &data);
    return {data, static_cast<std::size_t>(len)};
}

// A key pair of an API invoker or API provider function: its public key as the request carries it
// (PEM SubjectPublicKeyInfo) and its private key in a file, for a client to present the
// certificate the CCF issues for it.
struct KeyPair {
    std::unique_ptr<EVP_PKEY, PkeyFree> key{EVP_EC_gen("P-256")};
    std::filesystem::path dir;
    explicit KeyPair(const std::string& name) {
        dir = std::filesystem::temp_directory_path() /
              ("capif-it-" + std::to_string(::getpid()) + "-" + name);
        std::filesystem::create_directories(dir);
        std::FILE* f = std::fopen((dir / "key.pem").c_str(), "wb");
        PEM_write_PrivateKey(f, key.get(), nullptr, nullptr, 0, nullptr, nullptr);
        std::fclose(f);
    }
    ~KeyPair() { std::filesystem::remove_all(dir); }
    KeyPair(const KeyPair&) = delete;
    KeyPair& operator=(const KeyPair&) = delete;
    std::string public_pem() const {
        std::unique_ptr<BIO, BioFree> bio(BIO_new(BIO_s_mem()));
        PEM_write_bio_PUBKEY(bio.get(), key.get());
        return bio_string(bio.get());
    }
    // A client presenting `cert_pem` (issued by the CCF) with this key.
    http2::Client client(const std::string& cert_pem) const {
        std::ofstream(dir / "cert.pem") << cert_pem;
        return http2::Client(http2::TlsConfig{
            .cert_path = (dir / "cert.pem").string(),
            .key_path = (dir / "key.pem").string(),
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {},
        });
    }
};

inline std::string subject_cn(const std::string& pem) {
    std::unique_ptr<BIO, BioFree> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    std::unique_ptr<X509, X509Free> cert(PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr));
    if (!cert) {
        return {};
    }
    char buf[256] = {};
    X509_NAME_get_text_by_NID(X509_get_subject_name(cert.get()), NID_commonName, buf, sizeof(buf));
    return buf;
}

inline std::string credential(const std::string& aud = kCcfId) {
    sbi_core::jwt::Issuer issuer(CERTS_DIR "/capif-issuer/private.pem", kIss);
    return issuer.issue("capif-integration-test", aud, "", std::chrono::seconds(300)).token;
}

inline http2::ClientResponse send(http2::Client& c,
                                  const std::string& method,
                                  const std::string& url,
                                  const std::string& body = {},
                                  const std::string& content_type = "application/json",
                                  const std::string& bearer = {}) {
    http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.body = body;
    if (!body.empty()) {
        req.headers.emplace("content-type", content_type);
    }
    if (!bearer.empty()) {
        req.headers.emplace("authorization", "Bearer " + bearer);
    }
    auto resp = c.send(req);
    EXPECT_TRUE(resp.has_value()) << method << " " << url;
    return resp.has_value() ? *resp : http2::ClientResponse{};
}

inline std::string header(const http2::ClientResponse& r, const std::string& name) {
    const auto it = r.headers.find(name);
    return it == r.headers.end() ? std::string{} : it->second;
}

inline json body_of(const http2::ClientResponse& r) {
    return json::parse(r.body, nullptr, false);
}

// The onboarding listener requests no client certificate; the client still has one configured
// (sbi_core::http2::Client requires it), which the server never asks for.
inline http2::Client onboarding_client() {
    return http2::Client(http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
        .verify = {},
    });
}

// A TLS 1.3 client with NO certificate: true when the listener on `port` completes the handshake
// and answers the HTTP/2 preface with its SETTINGS frame (as
// test_sbi_tls_client_cert_optional.cpp). In TLS 1.3 a server that requires a certificate refuses
// it after the client's handshake, so a refusal shows as a failed read.
inline bool certless_client_is_served(unsigned short port) {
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
    if (!ec) {
        s.handshake(ssl::stream_base::client, ec);
    }
    if (ec) {
        return false;
    }
    std::string preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    preface.append(std::string_view("\x00\x00\x00\x04\x00\x00\x00\x00\x00", 9));
    boost::asio::write(s, boost::asio::buffer(preface), ec);
    std::array<unsigned char, 9> frame{};
    if (!ec) {
        boost::asio::read(s, boost::asio::buffer(frame), ec);
    }
    return !ec && frame[3] == 0x4;
}

inline json onboarding_request(const KeyPair& kp) {
    return json{{"onboardingInformation", {{"apiInvokerPublicKey", kp.public_pem()}}},
                {"notificationDestination", "https://invoker.example/notify"},
                {"apiInvokerInformation", "integration test"},
                {"supportedFeatures", "24"}};
}

} // namespace capif_test
