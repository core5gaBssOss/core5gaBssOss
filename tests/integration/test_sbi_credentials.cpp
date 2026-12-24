// ADR-0875 (gap SEC-02 of ADR-0860): certificates, CAs, revocation lists and token keys change
// while server and client run. Own CAs and certificates in a temporary folder, made with openssl;
// in-process server on an ephemeral port.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace std::chrono_literals;
namespace fs = std::filesystem;
using sbi_core::http2::Client;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::Request;
using sbi_core::http2::Response;
using sbi_core::http2::TlsConfig;

namespace {

constexpr auto kSeen = 1300ms; // files are looked at once a second

class Credentials : public ::testing::Test {
protected:
    void SetUp() override {
        std::string name = "/tmp/sbi-credentials-XXXXXX";
        dir_ = ::mkdtemp(name.data());
        ca("ca1");
        ca("ca2");
    }
    void TearDown() override {
        ::unsetenv("SBI_TLS_CRL_PATH");
        fs::remove_all(dir_);
    }

    std::string path(const std::string& name) const { return (dir_ / name).string(); }

    void sh(const std::string& command) const {
        ASSERT_EQ(std::system(("cd " + dir_.string() + " && { " + command + "; } 2>>log").c_str()),
                  0)
            << command;
    }

    void ca(const std::string& name) const {
        sh("openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 30 -subj "
           "/CN=" +
           name + " -addext keyUsage=critical,keyCertSign,cRLSign -keyout " + name + ".key -out " +
           name + ".crt && : > " + name + ".index && echo 01 > " + name + ".crlnumber");
    }

    // <name>.cert and <name>.key; put in place with a rename each, as a rotation does.
    void certificate(const std::string& name, const std::string& ca, const std::string& cn) const {
        sh("openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj /CN=" + cn +
           " -keyout n.key -out n.csr && printf 'subjectAltName=IP:127.0.0.1\n"
           "extendedKeyUsage=serverAuth,clientAuth\n' > n.ext && openssl x509 -req -in n.csr -CA " +
           ca + ".crt -CAkey " + ca + ".key -days 20 -extfile n.ext -out n.cert && mv n.key " +
           name + ".key && mv n.cert " + name + ".cert");
    }

    // The revocation list of ca1, with the certificate `revoked` on it.
    void revocation_list(const std::string& revoked, const std::string& more = "") const {
        std::ofstream(path("ca.cnf")) << "[ca]\ndefault_ca=d\n[d]\ndatabase=ca1.index\n"
                                         "crlnumber=ca1.crlnumber\ndefault_md=sha256\n"
                                         "default_crl_days=5\n";
        const std::string openssl = "openssl ca -config ca.cnf -cert ca1.crt -keyfile ca1.key ";
        if (!revoked.empty()) {
            sh(openssl + "-revoke " + revoked);
        }
        sh(openssl + "-gencrl " + more + " -out n.crl && mv n.crl crl.pem");
    }

    TlsConfig tls(const std::string& name, const std::string& trusted) const {
        return {.cert_path = path(name + ".cert"),
                .key_path = path(name + ".key"),
                .ca_path = path(trusted)};
    }

    fs::path dir_;
};

struct RunningServer {
    explicit RunningServer(const TlsConfig& tls)
        : server(ioc, "127.0.0.1", 0, tls), guard(boost::asio::make_work_guard(ioc)) {
        for (const char* method : {"GET", "POST"}) {
            server.add_route(method, "/who", [this](const Request& r) {
                ++served;
                return Response::json(200, "\"" + r.peer_cert_cn + "\"");
            });
        }
    }
    void start() {
        server.start();
        for (int i = 0; i < 4; ++i) {
            threads.emplace_back([this] { ioc.run(); });
        }
    }
    ~RunningServer() {
        guard.reset();
        ioc.stop();
        for (auto& t : threads) {
            t.join();
        }
    }
    std::string url(const std::string& p = "/who") const {
        return "https://127.0.0.1:" + std::to_string(server.local_port()) + p;
    }
    boost::asio::io_context ioc;
    sbi_core::http2::Server server;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard;
    std::vector<std::thread> threads;
    std::atomic<int> served{0};
};

// The body of a 200, else what went wrong.
std::string ask(Client& client, const std::string& url) {
    ClientRequest request;
    request.method = "POST"; // never repeated by a careful client
    request.url = url;
    request.body = "{}";
    const auto response = client.send(request);
    if (!response) {
        return "error: " + response.error();
    }
    return response->status == 200 ? response->body : "status " + std::to_string(response->status);
}

} // namespace

TEST_F(Credentials, NoRequestFailsWhileCertificatesOfBothSidesAndTheCaChange) {
    certificate("server", "ca1", "server-0");
    certificate("client", "ca1", "client-0");
    sh("cp ca1.crt trusted");
    RunningServer server(tls("server", "trusted"));
    server.start();
    Client client(tls("client", "trusted"));

    std::atomic<bool> stop{false};
    std::atomic<int> sent{0};
    std::mutex mutex;
    std::set<std::string> answers;
    std::vector<std::thread> load;
    for (int i = 0; i < 8; ++i) {
        load.emplace_back([&] {
            while (!stop) {
                const auto answer = ask(client, server.url());
                ++sent;
                const std::lock_guard lock(mutex);
                answers.insert(answer);
            }
        });
    }
    std::this_thread::sleep_for(300ms);
    certificate("server", "ca1", "server-1");
    certificate("client", "ca1", "client-1");
    std::this_thread::sleep_for(kSeen);
    // To another CA: first both are trusted, then the certificates change, then the old CA goes.
    sh("cat ca1.crt ca2.crt > t && mv t trusted");
    std::this_thread::sleep_for(kSeen);
    certificate("server", "ca2", "server-2");
    certificate("client", "ca2", "client-2");
    std::this_thread::sleep_for(kSeen);
    sh("cp ca2.crt t && mv t trusted");
    std::this_thread::sleep_for(kSeen);
    stop = true;
    for (auto& t : load) {
        t.join();
    }
    EXPECT_EQ(answers, (std::set<std::string>{"\"client-0\"", "\"client-1\"", "\"client-2\""}));
    EXPECT_EQ(server.served, sent); // none carried out twice
    EXPECT_GT(sent, 1000);
    std::printf("%d requests\n", sent.load());
}

TEST_F(Credentials, ACertificateWithoutItsKeyIsNotUsed) {
    certificate("server", "ca1", "server");
    certificate("client", "ca1", "client-0");
    RunningServer server(tls("server", "ca1.crt"));
    server.start();
    Client client(tls("client", "ca1.crt"));
    EXPECT_EQ(ask(client, server.url()), "\"client-0\"");
    certificate("other", "ca1", "client-1");
    sh("cp other.cert n && mv n client.cert && cp other.cert n && mv n server.cert");
    std::this_thread::sleep_for(kSeen);
    EXPECT_EQ(ask(client, server.url()), "\"client-0\"");
    Client fresh(tls("other", "ca1.crt")); // a new connection to the server's earlier pair
    EXPECT_EQ(ask(fresh, server.url()), "\"client-1\"");
    sh("cp other.key n && mv n client.key");
    std::this_thread::sleep_for(kSeen);
    EXPECT_EQ(ask(client, server.url()), "\"client-1\"");
}

TEST_F(Credentials, APeerOfARemovedCaIsRefusedAlsoOnItsOpenConnection) {
    certificate("server", "ca2", "server");
    certificate("old", "ca1", "old");
    certificate("new", "ca2", "new");
    sh("cat ca1.crt ca2.crt > trusted");
    RunningServer server(tls("server", "trusted"));
    server.start();
    Client old_peer(tls("old", "ca2.crt"));
    Client new_peer(tls("new", "ca2.crt"));
    EXPECT_EQ(ask(old_peer, server.url()), "\"old\"");
    EXPECT_EQ(ask(new_peer, server.url()), "\"new\"");
    sh("cp ca2.crt t && mv t trusted");
    std::this_thread::sleep_for(kSeen);
    EXPECT_EQ(ask(old_peer, server.url()).substr(0, 6), "error:");
    EXPECT_EQ(ask(old_peer, server.url()).substr(0, 6), "error:");
    EXPECT_EQ(server.served, 2);
    EXPECT_EQ(ask(new_peer, server.url()), "\"new\"");
}

TEST_F(Credentials, ARevokedPeerIsRefusedByServerAndClient) {
    certificate("server", "ca1", "server");
    certificate("good", "ca1", "good");
    certificate("bad", "ca1", "bad");
    revocation_list("");
    ::setenv("SBI_TLS_CRL_PATH", path("crl.pem").c_str(), 1);
    RunningServer server(tls("server", "ca1.crt"));
    server.start();
    Client good(tls("good", "ca1.crt"));
    Client bad(tls("bad", "ca1.crt"));
    EXPECT_EQ(ask(good, server.url()), "\"good\"");
    EXPECT_EQ(ask(bad, server.url()), "\"bad\"");
    revocation_list("bad.cert");
    std::this_thread::sleep_for(kSeen);
    EXPECT_EQ(ask(bad, server.url()).substr(0, 6), "error:");
    EXPECT_EQ(ask(good, server.url()), "\"good\"");
    EXPECT_EQ(server.served, 3);
    revocation_list("server.cert"); // now the client refuses the server
    std::this_thread::sleep_for(kSeen);
    EXPECT_EQ(ask(good, server.url()).substr(0, 6), "error:");
    EXPECT_EQ(server.served, 3);
}

TEST_F(Credentials, ARevocationListOutOfDateIsAnError) {
    certificate("server", "ca1", "server");
    certificate("client", "ca1", "client");
    revocation_list("", "-crl_lastupdate 20200101000000Z -crl_nextupdate 20200201000000Z");
    RunningServer unchecked(tls("server", "ca1.crt"));
    ::setenv("SBI_TLS_CRL_PATH", path("crl.pem").c_str(), 1);
    RunningServer checked(tls("server", "ca1.crt"));
    ::unsetenv("SBI_TLS_CRL_PATH");
    unchecked.start();
    checked.start();
    Client client(tls("client", "ca1.crt"));
    EXPECT_EQ(ask(client, unchecked.url()), "\"client\"");
    EXPECT_EQ(ask(client, checked.url()).substr(0, 6), "error:");
}

TEST_F(Credentials, TokensOfTheOldAndTheNewKeyAreGoodUntilTheOldOneGoes) {
    for (const std::string n : {"a", "b"}) {
        sh("openssl ecparam -name prime256v1 -genkey -noout -out " + n + ".pem && openssl ec -in " +
           n + ".pem -pubout -out " + n + ".pub");
    }
    sh("cp a.pem private && cp a.pub public");
    sbi_core::jwt::Issuer issuer(path("private"), "nrf");
    sbi_core::jwt::Verifier verifier(path("public"), "nrf");
    const auto issue = [&] { return issuer.issue("smf", "AMF", "namf-comm", 60s).token; };
    const auto old_token = issue();
    EXPECT_TRUE(verifier.verify(old_token).valid);
    sh("cat a.pub b.pub > n && mv n public");
    std::this_thread::sleep_for(kSeen);
    EXPECT_TRUE(verifier.verify(old_token).valid);
    sh("cp b.pem n && mv n private");
    std::this_thread::sleep_for(kSeen);
    const auto new_token = issue();
    EXPECT_TRUE(verifier.verify(old_token).valid);
    EXPECT_TRUE(verifier.verify(new_token).valid);
    EXPECT_FALSE(verifier.verify(issuer.issue("smf", "AMF", "x", -60s).token).valid);
    sh("echo broken > n && mv n public");
    std::this_thread::sleep_for(kSeen);
    EXPECT_TRUE(verifier.verify(new_token).valid);
    sh("cp b.pub n && mv n public");
    std::this_thread::sleep_for(kSeen);
    EXPECT_FALSE(verifier.verify(old_token).valid);
    EXPECT_TRUE(verifier.verify(new_token).valid);
}

// The NRF's key is withdrawn at once, with tokens of it in the callers' caches.
TEST_F(Credentials, ATokenThatIsRefusedIsReplacedAndTheRequestSentOnceMore) {
    certificate("server", "ca1", "server");
    certificate("client", "ca1", "client");
    RunningServer server(tls("server", "ca1.crt"));
    std::atomic<int> key{1};
    std::atomic<int> tokens{0};
    server.server.add_route("POST", "/oauth2/token", [&](const Request&) {
        ++tokens;
        return Response::json(200,
                              R"({"access_token":"key-)" + std::to_string(key) +
                                  R"(","token_type":"Bearer","expires_in":3600})");
    });
    server.server.add_route("POST", "/nsmf-pdusession/v1/sm-contexts", [&](const Request& r) {
        const auto it = r.headers.find("authorization");
        const bool good =
            it != r.headers.end() && it->second == "Bearer key-" + std::to_string(key);
        return Response::json(good ? 200 : 401, "\"done\"");
    });
    server.start();
    Client nrf(tls("client", "ca1.crt"));
    Client client(tls("client", "ca1.crt"));
    sbi_core::TokenSource source(nrf, server.url("/oauth2/token"), "smf-1");
    sbi_core::attach_tokens(client, source);
    const auto url = server.url("/nsmf-pdusession/v1/sm-contexts");
    EXPECT_EQ(ask(client, url), "\"done\"");
    key = 2;
    EXPECT_EQ(ask(client, url), "status 401"); // the token is new: the NRF is not asked again yet
    EXPECT_EQ(tokens, 1);
    std::this_thread::sleep_for(5100ms);
    EXPECT_EQ(ask(client, url), "\"done\"");
    EXPECT_EQ(tokens, 2);

    // The same for a caller that puts the token on the request itself.
    sbi_core::OAuth2Client own(nrf, server.url("/oauth2/token"), "amf-1", "nsmf-pdusession", "SMF");
    Client plain(tls("client", "ca1.crt"));
    ClientRequest request;
    request.method = "POST";
    request.url = url;
    request.body = "{}";
    request.headers.emplace("authorization", "Bearer " + own.get_bearer_token().value());
    EXPECT_EQ(plain.send(request)->status, 200);
    std::this_thread::sleep_for(5100ms);
    key = 3;
    EXPECT_EQ(plain.send(request)->status, 200);
    EXPECT_EQ(plain.send(request)->status, 200); // still the refused one: the new one is known
    EXPECT_EQ(tokens, 4);
    request.headers.clear();
    request.headers.emplace("authorization", "Bearer of-somebody-else");
    EXPECT_EQ(plain.send(request)->status, 401);
    EXPECT_EQ(tokens, 4);
}
