// ADR-1104: TS 29.176 5.2.2 and TS 23.228 AC.6, with the real MF binary's classes; phones and
// applications are ends of the same data channel library.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <netinet/in.h>
#include <optional>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp" // TS 29.176 is in this group
#include "data_channel/engine.hpp"
#include "http_lines.hpp"
#include "media_contexts.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using data_channel::Certificate;
using data_channel::Engine;
using data_channel::Message;
using data_channel::State;
using mf::HttpLines;
using mf::MediaContexts;
using mf::RequestRewriter;
using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kHere = "127.0.0.1";

TEST(MfHttp, PutsTheRootInFrontAndKeepsThePhoneInside) {
    RequestRewriter to("https://apps.example.com:8443/a1b2/");
    EXPECT_EQ(to.feed("GET / HT").value(), "");
    EXPECT_EQ(to.feed("TP/1.1\r\nHost: dc\r\nAccept: */*\r\n\r\nPOST /x?y=1 HTTP/1.1\r\n").value(),
              "GET /a1b2/ HTTP/1.1\r\nAccept: */*\r\nHost: apps.example.com:8443\r\n\r\n");
    EXPECT_EQ(to.feed("content-LENGTH: 5\r\n\r\nab").value(),
              "POST /a1b2/x?y=1 HTTP/1.1\r\ncontent-LENGTH: 5\r\nHost: "
              "apps.example.com:8443\r\n\r\nab");
    EXPECT_EQ(to.feed("cdeGET http://any/b HTTP/1.1\r\n\r\n").value(),
              "cdeGET /a1b2/b HTTP/1.1\r\nHost: apps.example.com:8443\r\n\r\n");
    for (const char* bad : {"GET /../secret HTTP/1.1\r\n\r\n",
                            "GET /a/.. HTTP/1.1\r\n\r\n",
                            "GET /%2e%2E/secret HTTP/1.1\r\n\r\n",
                            "GET /a%2f..%2fb HTTP/1.1\r\n\r\n",
                            "GET * HTTP/1.1\r\n\r\n",
                            "GET / HTTP/2\r\n\r\n",
                            "GET /\r\n\r\n",
                            "GET / HTTP/1.1\r\nbroken\r\n\r\n",
                            "GET / HTTP/1.1\r\nA : b\r\n\r\n",
                            "GET / HTTP/1.1\r\nA: b\nHost: x\r\n\r\n",
                            "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",
                            "POST / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n",
                            "POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n"}) {
        EXPECT_FALSE(RequestRewriter("https://a/b").feed(bad).has_value()) << bad;
    }
    EXPECT_FALSE(RequestRewriter("").feed(std::string(20000, 'x')).has_value());
    EXPECT_EQ(RequestRewriter("").feed("GET /a HTTP/1.1\r\nHost: dc\r\n\r\n").value(),
              "GET /a HTTP/1.1\r\nHost: dc\r\n\r\n");
    for (const char* bad : {"ftp://a/b", "https://", "a", "https://a/b\r\nX: y", "https://a/?q"}) {
        EXPECT_THROW(RequestRewriter{bad}, std::invalid_argument) << bad;
    }
}

// A web server for one connection after the other; it says which request it got.
class WebServer {
public:
    WebServer() : listener_(::socket(AF_INET, SOCK_STREAM, 0)) {
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof at;
        ::bind(listener_, reinterpret_cast<sockaddr*>(&at), sizeof at);
        ::listen(listener_, 5);
        ::getsockname(listener_, reinterpret_cast<sockaddr*>(&at), &length);
        port = ntohs(at.sin_port);
        thread_ = std::thread([this] { run(); });
    }
    ~WebServer() {
        ::shutdown(listener_, SHUT_RDWR);
        thread_.join();
        ::close(listener_);
    }
    std::uint16_t port = 0;

private:
    void run() const {
        for (int peer = 0; (peer = ::accept(listener_, nullptr, nullptr)) >= 0;) {
            std::string got;
            char some[4096];
            while (!got.contains("\r\n\r\n")) {
                const auto length = ::read(peer, some, sizeof some);
                if (length <= 0) {
                    break;
                }
                got.append(some, static_cast<std::size_t>(length));
            }
            const auto said = got.substr(0, got.find("\r\n"));
            const auto answer =
                "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(said.size()) + "\r\n\r\n" +
                said;
            EXPECT_GT(::write(peer, answer.data(), answer.size()), 0);
            ::close(peer);
        }
    }
    int listener_;
    std::thread thread_;
};

class Mf : public ::testing::Test {
protected:
    Mf()
        : engine_(certificate_), lines_(certificate_), contexts_({.mb_address = kHere,
                                                                  .mdc_address = kHere,
                                                                  .first_port = 42000,
                                                                  .last_port = 42005,
                                                                  .most = 3,
                                                                  .unused = 60s},
                                                                 certificate_,
                                                                 engine_,
                                                                 lines_) {}

    // A phone or an application: an end of its own, which hears.
    struct Other {
        Engine::Id id = 0;
        std::uint16_t port = 0;
    };
    Other other(std::uint16_t port) {
        Other out{.id = 0, .port = port};
        out.id = engine_
                     .open({kHere, port},
                           5000,
                           {.message =
                                [this, port](Message message) {
                                    const std::lock_guard lock(mutex_);
                                    heard_[port].push_back(std::move(message));
                                    news_.notify_all();
                                },
                            .state =
                                [this, port](State state) {
                                    const std::lock_guard lock(mutex_);
                                    states_[port] = state;
                                    news_.notify_all();
                                }})
                     .value();
        return out;
    }
    bool is(const Other& one, State state) {
        std::unique_lock lock(mutex_);
        return news_.wait_for(lock, 10s, [&] { return states_[one.port] == state; });
    }
    std::string hear(const Other& one, std::size_t octets = 1) {
        std::unique_lock lock(mutex_);
        std::string all;
        news_.wait_for(lock, 10s, [&] {
            all.clear();
            for (const auto& message : heard_[one.port]) {
                all += message.data;
            }
            return all.size() >= octets;
        });
        heard_[one.port].clear();
        return all;
    }
    static json place(std::uint16_t port) {
        return {{"ip", {{"ipv4Addr", kHere}}}, {"transport", "UDP"}, {"portNumber", port}};
    }
    json media(const std::string& id,
               const std::string& mode,
               const Other& phone,
               const std::vector<int>& streams) const {
        json out{{"mediaId", id},
                 {"mediaResourceType", "DC"},
                 {"remoteMbEndpoint", place(phone.port)},
                 {"dcMedia",
                  {{"mediaProxyConfig", mode},
                   {"streams", json::object()},
                   {"remoteDcEndpoint",
                    {{"sctpPort", 5000},
                     {"fingerprints", json::array({certificate_.fingerprint()})},
                     {"tlsId", "abc"},
                     {"securitySetup", "ACTPASS"}}}}}};
        for (const int stream : streams) {
            out["dcMedia"]["streams"][std::to_string(stream)] = {{"streamId", stream},
                                                                 {"subprotocol", "http"}};
        }
        return out;
    }
    static json context(const std::vector<json>& medias) {
        json out{{"terminations", json::array()}};
        for (const auto& one : medias) {
            out["terminations"].push_back({{"terminationId", ""}, {"medias", json::array({one})}});
        }
        return out;
    }
    static const json& first(const json& context, std::size_t termination = 0) {
        return context.at("terminations").at(termination).at("medias").at(0);
    }
    // The phone answers what the MF offered or answered.
    void meet(const Other& one, const json& endpoint, const json& security) {
        engine_.connect(one.id,
                        {.at = {kHere, endpoint.at("portNumber").get<std::uint16_t>()},
                         .sctp_port = security.value("sctpPort", std::uint16_t{5000}),
                         .fingerprints = security.at("fingerprints")},
                        security.at("securitySetup") == "PASSIVE");
    }
    void meet(const Other& phone, const json& media) {
        meet(phone, media.at("localMbEndpoint"), media.at("dcMedia").at("localDcEndpoint"));
    }

    Certificate certificate_;
    Engine engine_;
    HttpLines lines_;
    MediaContexts contexts_;
    std::mutex mutex_;
    std::condition_variable news_;
    std::map<std::uint16_t, std::vector<Message>> heard_;
    std::map<std::uint16_t, State> states_;
};

// AG.2.2: a phone and an application, each with a connection of its own to the MF.
TEST_F(Mf, JoinsAPhoneWithAnApplication) {
    const auto phone = other(42101);
    const auto app = other(42102);
    auto one = media("m1", "DC_APPLICATION_PROXY", phone, {1000, 1002});
    one["dcMedia"]["mdc2Info"] = {{"mdc2Protocol", "UDP/DTLS/SCTP"}};
    const auto made = contexts_.create("imsas", context({one}));
    ASSERT_TRUE(made.has_value()) << made.error().why;
    const auto& info = first(*made);
    EXPECT_EQ(info.at("dcMedia").at("localDcEndpoint").at("securitySetup"), "ACTIVE");
    const auto& mdc2 = info.at("dcMedia").at("mdc2Info");
    EXPECT_EQ(mdc2.at("localMdc2Endpoint").at("securitySetup"), "ACTPASS") << "an offer";
    EXPECT_FALSE(made->at("terminations").at(0).at("terminationId").get<std::string>().empty());
    meet(phone, info);
    ASSERT_TRUE(is(phone, State::Up));

    // The application answers, and becomes known by an update.
    const json answer{{"ip", {{"ipv4Addr", kHere}}},
                      {"portNumber", app.port},
                      {"sctpPort", 5000},
                      {"fingerprints", json::array({certificate_.fingerprint()})},
                      {"tlsId", "app"},
                      {"securitySetup", "PASSIVE"}};
    const auto id = made->at("contextId").get<std::string>();
    const std::string at = "/terminations/0/medias/0/dcMedia/mdc2Info/remoteMdc2Endpoint";
    engine_.connect(app.id,
                    {.at = {kHere, mdc2.at("localMdc2Endpoint").at("portNumber")},
                     .sctp_port = 5000,
                     .fingerprints = {certificate_.fingerprint()}},
                    false);
    const auto after = contexts_.update(
        "imsas", id, json::array({{{"op", "add"}, {"path", at}, {"value", answer}}}));
    ASSERT_TRUE(after.has_value()) << after.error().why;
    EXPECT_EQ(first(**after).at("localMbEndpoint"), info.at("localMbEndpoint"));
    ASSERT_TRUE(is(app, State::Up));
    engine_.send(phone.id, {.stream = 1000, .kind = 51, .data = "to the app"});
    EXPECT_EQ(hear(app), "to the app");
    engine_.send(app.id, {.stream = 1002, .kind = 53, .data = "to the phone"});
    EXPECT_EQ(hear(phone), "to the phone");
    EXPECT_EQ(contexts_.counts().up, 2U);

    const auto wrong = contexts_.update("imsas",
                                        id,
                                        json::array({{{"op", "add"},
                                                      {"path",
                                                       "/terminations/0/medias/0/dcMedia/"
                                                       "streams/1000/order"},
                                                      {"value", "yes"}}}));
    ASSERT_FALSE(wrong.has_value());
    EXPECT_EQ(wrong.error().status, 400);

    // TS 29.176 table 6.1.6.2.4-1 note 1: what is connected stays.
    auto moved = answer;
    moved["portNumber"] = 1;
    const auto no = contexts_.update(
        "imsas", id, json::array({{{"op", "replace"}, {"path", at}, {"value", moved}}}));
    ASSERT_FALSE(no.has_value());
    EXPECT_EQ(no.error().cause, "MEDIA_CONNECTION_CHANGED");
    EXPECT_EQ(contexts_.remove("another", id)->cause, "CONTEXT_NOT_FOUND");
    EXPECT_FALSE(contexts_.remove("imsas", id).has_value());
    EXPECT_TRUE(is(phone, State::Down));
    EXPECT_TRUE(is(app, State::Down));
    EXPECT_EQ(contexts_.remove("imsas", id)->status, 404);
}

// AC.7.2: the channel of two phones through the MF, which another one joins.
TEST_F(Mf, JoinsPhonesStreamByStream) {
    const auto a = other(42111);
    const auto b = other(42112);
    const auto c = other(42113);
    const auto made = contexts_.create("imsas",
                                       context({media("a", "DC_APPLICATION_PROXY", a, {1000, 1002}),
                                                media("b", "DC_APPLICATION_PROXY", b, {1000})}));
    ASSERT_TRUE(made.has_value()) << made.error().why;
    meet(a, first(*made, 0));
    meet(b, first(*made, 1));
    ASSERT_TRUE(is(a, State::Up) && is(b, State::Up));
    engine_.send(a.id, {.stream = 1002, .kind = 51, .data = "nobody has it"});
    engine_.send(a.id, {.stream = 1000, .kind = 51, .data = "hello"});
    EXPECT_EQ(hear(b), "hello");

    const auto id = made->at("contextId").get<std::string>();
    const auto add = [&](const json& one) {
        return contexts_.update(
            "imsas",
            id,
            json::array({{{"op", "add"},
                          {"path", "/terminations/-"},
                          {"value", context({one}).at("terminations").at(0)}}}));
    };
    EXPECT_EQ(add(media("a", "DC_APPLICATION_PROXY", c, {1000})).error().cause,
              "MEDIA_ID_CONFLICT");
    const auto more = add(media("c", "DC_APPLICATION_PROXY", c, {1000, 1002}));
    ASSERT_TRUE(more.has_value()) << more.error().why;
    meet(c, first(**more, 2));
    ASSERT_TRUE(is(c, State::Up));
    engine_.send(a.id, {.stream = 1000, .kind = 51, .data = "to both"});
    EXPECT_EQ(hear(b), "to both");
    EXPECT_EQ(hear(c), "to both");

    // 5.2.2.3.1: what only goes needs no answer.
    const auto less = contexts_.update(
        "imsas", id, json::array({{{"op", "remove"}, {"path", "/terminations/1"}}}));
    ASSERT_TRUE(less.has_value());
    EXPECT_FALSE(less->has_value());
    EXPECT_TRUE(is(b, State::Down));
    engine_.send(c.id, {.stream = 1002, .kind = 51, .data = "still here"});
    EXPECT_EQ(hear(a), "still here");
}

// AC.7.1: the phone loads an application over its bootstrap channel, from the DCSF or a server.
TEST_F(Mf, TakesTheRequestsOfAPhoneToAServer) {
    const WebServer web;
    const auto phone = other(42121);
    auto one = media("m1", "HTTP_PROXY", phone, {0, 1000});
    one["dcMedia"]["mdc2Info"] = {
        {"mdc2Protocol", "TCP"},
        {"remoteMdc2Endpoint", {{"ip", {{"ipv4Addr", kHere}}}, {"portNumber", web.port}}}};
    one["dcMedia"]["replaceHttpUrl"]["0"] = {{"streamId", 0},
                                             {"replaceHttpUrl", "http://dcsf.example/root-7"}};
    const auto made = contexts_.create("imsas", context({one}));
    ASSERT_TRUE(made.has_value()) << made.error().why;
    meet(phone, first(*made));
    ASSERT_TRUE(is(phone, State::Up));
    const auto asks = [&](std::uint16_t stream, const std::string& line) {
        engine_.send(phone.id,
                     {.stream = stream, .kind = 51, .data = line + " HTTP/1.1\r\nHost: x\r\n\r\n"});
        return hear(phone, 45);
    };
    EXPECT_TRUE(asks(0, "GET /").ends_with("\r\n\r\nGET /root-7/ HTTP/1.1"));
    EXPECT_TRUE(asks(0, "GET /app.js").ends_with("GET /root-7/app.js HTTP/1.1")) << "once more";
    EXPECT_TRUE(asks(1000, "GET /as-it-is").ends_with("GET /as-it-is HTTP/1.1"));
    EXPECT_TRUE(asks(0, "GET /../x").starts_with("HTTP/1.1 400 "));
}

TEST_F(Mf, LooksAtTheCertificateOfTheServer) {
    const auto phone = other(42131);
    auto one = media("m1", "HTTP_PROXY", phone, {0});
    one["dcMedia"]["mdc1Info"] = {{"remoteMdc1Endpoint",
                                   {{"ip", {{"ipv4Addr", kHere}}},
                                    {"portNumber", 9},
                                    {"fingerprints", json::array({certificate_.fingerprint()})}}}};
    const auto made = contexts_.create("imsas", context({one}));
    ASSERT_TRUE(made.has_value()) << made.error().why;
    EXPECT_EQ(
        first(*made).at("dcMedia").at("mdc1Info").at("localMdc1Endpoint").at("fingerprints").at(0),
        certificate_.fingerprint());
    meet(phone, first(*made));
    ASSERT_TRUE(is(phone, State::Up));
    engine_.send(phone.id, {.stream = 0, .kind = 51, .data = "GET / HTTP/1.1\r\n\r\n"});
    EXPECT_TRUE(hear(phone, 40).starts_with("HTTP/1.1 502 ")) << "nobody is there";
}

// AC.6 "UDP Proxy": the phones have their DTLS with each other.
TEST_F(Mf, PassesPacketsOnUnread) {
    const auto a = other(42141);
    const auto b = other(42142);
    auto one = media("a", "UDP_PROXY", a, {1000});
    auto two = media("b", "UDP_PROXY", b, {1000});
    const auto made = contexts_.create("imsas", context({one, two}));
    ASSERT_TRUE(made.has_value()) << made.error().why;
    EXPECT_FALSE(first(*made).at("dcMedia").contains("localDcEndpoint"));
    const auto security = [&](const char* setup) {
        return json{{"fingerprints", json::array({certificate_.fingerprint()})},
                    {"securitySetup", setup}};
    };
    meet(b, first(*made, 1).at("localMbEndpoint"), security("ACTIVE"));
    meet(a, first(*made, 0).at("localMbEndpoint"), security("PASSIVE"));
    ASSERT_TRUE(is(a, State::Up) && is(b, State::Up));
    engine_.send(a.id, {.stream = 1000, .kind = 51, .data = "through"});
    EXPECT_EQ(hear(b), "through");
}

TEST_F(Mf, SaysWhatItCannotDo) {
    const auto phone = other(42151);
    const auto good = [&] {
        auto one = media("m", "DC_APPLICATION_PROXY", phone, {1000});
        one["dcMedia"]["mdc2Info"] = json::object();
        return one;
    };
    const auto cause = [&](const json& wanted) {
        const auto made = contexts_.create("imsas", wanted);
        return made.has_value() ? "made" : made.error().cause;
    };
    const std::string wrong = "MANDATORY_IE_INCORRECT";
    auto one = good();
    one["mediaResourceType"] = "AUDIO";
    EXPECT_EQ(cause(context({one})), wrong);
    one = good();
    one["avatarMedia"] = json::object();
    EXPECT_EQ(cause(context({one})), wrong);
    one = good();
    one["dcMedia"]["streams"]["7"] = {{"streamId", 8}, {"subprotocol", ""}};
    EXPECT_EQ(cause(context({one})), wrong);
    one = good();
    one["dcMedia"]["remoteDcEndpoint"]["fingerprints"] = json::array();
    EXPECT_EQ(cause(context({one})), wrong) << "anybody could be the phone";
    one = good();
    one["dcMedia"]["mdc2Info"]["mdc2Protocol"] = "TCP";
    EXPECT_EQ(cause(context({one})), wrong);
    EXPECT_EQ(cause(context({good(), good()})), "MEDIA_ID_CONFLICT");
    EXPECT_EQ(contexts_.counts().contexts, 0U);

    // Six ports: three channels with MDC2. What was begun for the fourth goes back.
    auto two = good();
    two["mediaId"] = "m2";
    auto three = good();
    three["mediaId"] = "m3";
    auto four = good();
    four["mediaId"] = "m4";
    EXPECT_EQ(cause(context({good(), two, three, four})), "INSUFFICIENT_RESOURCES");
    EXPECT_EQ(cause(context({good(), two, three})), "made");
    EXPECT_EQ(cause(context({good()})), "INSUFFICIENT_RESOURCES");

    // Nobody came: it goes, and its ports are free.
    contexts_.sweep(MediaContexts::Clock::now() + 50s);
    EXPECT_EQ(contexts_.counts().contexts, 1U);
    contexts_.sweep(MediaContexts::Clock::now() + 61s);
    EXPECT_EQ(contexts_.counts().contexts, 0U);
    EXPECT_EQ(cause(context({good(), two, three})), "made");
}

// The program, with the real NRF: TS 29.176 6.1.3 over HTTP/2.
TEST_F(Mf, AnswersOverHttpAsItsApiSays) {
    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/mf.json");
    auto config = json::parse(in);
    config.merge_patch({{"first_media_port", 42300}, {"media_ports", 10}});
    const auto file = std::string(::testing::TempDir()) + "mf-test.json";
    std::ofstream(file) << config.dump();
    ::setenv("MF_CONFIG_FILE", file.c_str(), 1);
    const nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::wait_tcp_listening(7777);
    const nf_test::SpawnedProcess program(MF_PATH);
    nf_test::wait_tcp_listening(7865);
    ::unsetenv("MF_CONFIG_FILE");
    http2::Client client({.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                          .key_path = CERTS_DIR "/hello-nf/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}});
    const std::string contexts = "https://127.0.0.1:7865/nmf-mrm/v1/contexts";
    http2::ClientResponse got;
    const auto send = [&](const std::string& method,
                          const std::string& url,
                          const json& body,
                          const std::string& type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        auto resp = client.send(req);
        got = resp.has_value() ? *resp : http2::ClientResponse{};
        return static_cast<int>(got.status);
    };
    EXPECT_EQ(send("POST", contexts, json::object()), 401) << "no token";
    nf_test::attach_test_tokens(client);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] { return send("DELETE", contexts + "/none", json()) == 404; }, 20s));
    EXPECT_EQ(json::parse(got.body).at("cause"), "CONTEXT_NOT_FOUND");

    const auto phone = other(42161);
    auto one = media("m", "DC_APPLICATION_PROXY", phone, {1000});
    one["dcMedia"]["mdc2Info"] = json::object();
    ASSERT_EQ(send("POST", contexts, context({one})), 201) << got.body;
    const auto made = json::parse(got.body);
    EXPECT_NO_THROW(made.get<sbi_gen::MediaContext>());
    const auto at = got.headers.find("location");
    ASSERT_NE(at, got.headers.end());
    const auto location = at->second;
    EXPECT_EQ(location, contexts + "/" + made.at("contextId").get<std::string>());
    // The certificate of the program, not that of this test.
    EXPECT_NE(first(made).at("dcMedia").at("localDcEndpoint").at("fingerprints").at(0),
              certificate_.fingerprint());
    meet(phone, first(made));
    EXPECT_TRUE(is(phone, State::Up));

    EXPECT_EQ(send("POST", contexts, {{"terminations", 7}}), 400);
    EXPECT_EQ(send("PATCH", location, json::object()), 415);
    EXPECT_EQ(send("PATCH",
                   location,
                   json::array({{{"op", "remove"}, {"path", "/terminations/0"}}}),
                   "application/json-patch+json"),
              400)
        << "the last one";
    EXPECT_EQ(send("DELETE", location, json()), 204);
    EXPECT_TRUE(is(phone, State::Down));
}

} // namespace
