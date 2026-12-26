// ADR-0911: the GBA BSF. Bootstrapping on Ub (TS 33.220 4.5.2, TS 24.109 clause 4 and annex A), the
// keys (TS 33.220 annex B), the push information (TS 33.223 5.3) and what a NAF gets (TS 33.220
// 4.4.6). The expected keys come from a separate program (Python's hmac and openssl enc), not from
// this code.

#include "sbi_core/http_digest.hpp"
#include "sbi_core/impi.hpp"

#include <boost/asio.hpp>
#include <nlohmann/json.hpp>

#include <map>
#include <numeric>
#include <string>
#include <vector>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "bootstrapping.hpp"
#include "gba_keys.hpp"
#include "naf_service.hpp"
#include "ub_listener.hpp"

#include <gtest/gtest.h>

namespace {

using namespace gba_bsf;
using namespace std::chrono_literals;
using nlohmann::json;
namespace digests = sbi_core::http_digest;

const std::string kImpi = "999700000000101@ims.mnc070.mcc999.3gppnetwork.org";
const std::string kBsf = "bsf.mnc070.mcc999.pub.3gppnetwork.org";
const std::string kFqdn = "self-care.operator.test";
const std::string kProtocol = "0100011302";
const auto kNow = Clock::from_time_t(1'798'000'000);

template <std::size_t N> std::array<std::uint8_t, N> count_from(std::uint8_t first) {
    std::array<std::uint8_t, N> out{};
    std::iota(out.begin(), out.end(), first);
    return out;
}

Vector reference_vector() {
    return {.rand = count_from<16>(0x30),
            .autn = count_from<16>(0x40),
            .xres = {1, 2, 3, 4, 5, 6, 7, 8},
            .ck = count_from<16>(0x10),
            .ik = count_from<16>(0x20)};
}

// The HSS. Each vector has another RAND.
struct FakeSubscribers : Subscribers {
    tl::expected<SubscriberAnswer, SourceError> get(const std::string& ue_id,
                                                    const std::optional<Resync>& resync) override {
        asked.push_back(ue_id);
        last_resync = resync;
        if (error.has_value()) {
            return tl::make_unexpected(*error);
        }
        auto av = reference_vector();
        av.rand[15] = static_cast<std::uint8_t>(asked.size());
        return SubscriberAnswer{.av = av, .impi = kImpi, .guss = guss};
    }
    std::vector<std::string> asked;
    std::optional<Resync> last_resync;
    std::optional<SourceError> error;
    json guss;
};

std::string header(const UbResponse& resp, const std::string& name) {
    for (const auto& [key, value] : resp.headers) {
        if (key == name) {
            return value;
        }
    }
    return "";
}

std::string between(const std::string& text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    return at == std::string::npos
               ? ""
               : text.substr(at + from.size(), text.find(to, at) - at - from.size());
}

class GbaBootstrapping : public ::testing::Test {
protected:
    GbaBootstrapping()
        : bsf({.names = {kBsf},
               .key_lifetime = 1h,
               .challenge_lifetime = 60s,
               .most_failures = 3,
               .most_sessions = 100,
               .most_challenges = 100},
              hss) {}

    UbResponse first(const std::string& user, Clock::time_point now = kNow) {
        return bsf.handle({.method = "GET",
                           .target = "/",
                           .authorization = "Digest username=\"" + user + "\", realm=\"" + kBsf +
                                            "\", nonce=\"\", uri=\"/\", response=\"\"",
                           .user_agent = "phone 3gpp-gba-tmpi",
                           .body = ""},
                          now);
    }
    // The answer of a UE whose SIM gives `res`.
    UbRequest solve(const UbResponse& challenge,
                    const std::string& user,
                    const std::string& res,
                    const std::string& auts = "") {
        digest = digests::parse(header(challenge, "WWW-Authenticate")).value_or(digest);
        digest["username"] = user;
        digest["uri"] = "/";
        digest["nc"] = "00000001";
        digest["cnonce"] = "6629fae49393a05397450978507c4ef1";
        digest["response"] = digests::response(digests::Hash::kMd5, digest, res, "GET", "");
        std::string text = "Digest ";
        for (const char* name :
             {"username", "realm", "nonce", "uri", "cnonce", "response", "opaque"}) {
            text += std::string(name) + "=" + digests::quoted(digest[name]) + ", ";
        }
        text += "qop=auth-int, nc=00000001, algorithm=AKAv1-MD5";
        if (!auts.empty()) {
            text += ", auts=\"" + auts + "\"";
        }
        return {.method = "GET",
                .target = "/",
                .authorization = text,
                .user_agent = "phone 3gpp-gba-tmpi",
                .body = ""};
    }

    const std::string res{"\1\2\3\4\5\6\7\10"};
    FakeSubscribers hss;
    Bootstrapping bsf;
    std::map<std::string, std::string> digest;
};

TEST(GbaKeys, AreThoseOfTs33220AnnexB) {
    const auto av = reference_vector();
    const auto id = naf_id(kFqdn, kProtocol);
    ASSERT_TRUE(id.has_value());
    EXPECT_EQ(aka_crypto::to_hex(ks_naf(ks_of(av), av.rand, kImpi, *id)),
              "f4c2e34bc0534d459bbd98ac25359ff04c621c50fd3f8c67a4f8f9f1914a49b7");
    EXPECT_EQ(aka_crypto::to_hex(ks_int_naf(ks_of(av), av.rand, kImpi, *id)),
              "50c3bc590e6b616430e1088b8cbbac5716e8ca0a8f15224a7e2f21c29be9549a");
    const auto tmpi = tmpi_of(ks_of(av), av.rand, kImpi, kBsf);
    EXPECT_EQ(tmpi, "H0ll2cca6sB4K5dhNI8BCoCiwjR2DeHH@tmpi.bsf.3gppnetwork.org");
    EXPECT_TRUE(is_tmpi(tmpi));
    EXPECT_FALSE(is_tmpi(kImpi));
    for (const char* bad : {"", "01000113", "010001130", "01000113zz", "010001130203"}) {
        EXPECT_FALSE(naf_id(kFqdn, bad).has_value()) << bad;
    }
}

TEST(GbaKeys, AUiccThatKeepsTheKeysGetsItsOwnAutn) {
    const auto av = for_gba_u(reference_vector());
    EXPECT_EQ(aka_crypto::to_hex(av.autn), "404142434445464714763f96eb33f851");
    EXPECT_EQ(av.xres, (Bytes{1, 2, 3, 4, 5, 6, 7, 9}));
}

TEST(GbaKeys, ThePushInformationIsThatOfTs33223) {
    PushInfo info{.uicc_app_label = "",
                  .gba_u = false,
                  .naf_id = naf_id(kFqdn, kProtocol).value(),
                  .key_expiry = Clock::from_time_t(1'798'761'600),
                  .p_tid = "ptid-0123456789-abcdef"};
    const auto made = push_info(info, reference_vector(), kImpi);
    ASSERT_TRUE(made.has_value());
    EXPECT_EQ(aka_crypto::to_hex(*made),
              "10303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f001c73656c662d6361"
              "72652e6f70657261746f722e746573740100011302597d43cd51694121695778fa05b97ddf215028a9c9"
              "5e636e2f361ff3d0e23e");
    info.p_tid = std::string(256, 'x');
    EXPECT_FALSE(push_info(info, reference_vector(), kImpi).has_value());
}

TEST(GbaKeys, TheImpiOfAUeWithoutAnIsim) {
    EXPECT_EQ(sbi_core::impi::from_imsi("999700000000101", 2), kImpi);
    EXPECT_EQ(sbi_core::impi::imsi_of(kImpi), "999700000000101");
    EXPECT_EQ(sbi_core::impi::imsi_of("310150123456789@ims.mnc150.mcc310.3gppnetwork.org"),
              "310150123456789");
    for (const char* other : {"999700000000101@ims.mnc071.mcc999.3gppnetwork.org",
                              "999700000000101@ims.mnc070.mcc998.3gppnetwork.org",
                              "user@operator.com",
                              "99970x000000101@ims.mnc070.mcc999.3gppnetwork.org",
                              ""}) {
        EXPECT_FALSE(sbi_core::impi::imsi_of(other).has_value()) << other;
    }
}

TEST_F(GbaBootstrapping, ASimOpensAKeyAndTheNextTimeItHasATemporaryName) {
    const auto challenge = first(kImpi);
    ASSERT_EQ(challenge.status, 401U);
    EXPECT_NE(header(challenge, "Server").find("3gpp-gba-tmpi"), std::string::npos);
    const auto offered = digests::parse(header(challenge, "WWW-Authenticate")).value();
    EXPECT_EQ(offered.at("realm"), kBsf);
    EXPECT_EQ(offered.at("algorithm"), "AKAv1-MD5");
    EXPECT_EQ(offered.at("qop"), "auth-int");
    auto av = reference_vector();
    av.rand[15] = 1;
    Bytes nonce(av.rand.begin(), av.rand.end());
    nonce.insert(nonce.end(), av.autn.begin(), av.autn.end());
    EXPECT_EQ(aka_crypto::eap::base64_decode(offered.at("nonce")), nonce);

    const auto done = bsf.handle(solve(challenge, kImpi, res), kNow + 1s);
    ASSERT_EQ(done.status, 200U);
    EXPECT_EQ(header(done, "Content-Type"), "application/vnd.3gpp.bsf+xml");
    // The network proves itself too, and that nobody changed the body (qop auth-int).
    EXPECT_EQ(digests::parse("Digest " + header(done, "Authentication-Info"))->at("rspauth"),
              digests::response(digests::Hash::kMd5, digest, res, "", done.body));
    const auto b_tid = between(done.body, "<btid>", "</btid>");
    EXPECT_EQ(b_tid, aka_crypto::eap::base64_encode({av.rand.begin(), av.rand.end()}) + "@" + kBsf);
    EXPECT_EQ(between(done.body, "<lifetime>", "</lifetime>"), "2026-12-23T05:26:41Z");

    const auto session = bsf.session(b_tid, kNow + 1s);
    ASSERT_TRUE(session.has_value());
    EXPECT_EQ(session->ks, ks_of(av));
    EXPECT_EQ(session->impi, kImpi);
    EXPECT_FALSE(bsf.session(b_tid, kNow + 1h + 1s).has_value()) << "its lifetime is over";

    // The second time it does not say who it is.
    const auto tmpi = tmpi_of(session->ks, session->rand, kImpi, kBsf);
    const auto again = first(tmpi, kNow + 2s);
    ASSERT_EQ(again.status, 401U);
    EXPECT_EQ(hss.asked.back(), "impi-" + kImpi);
    EXPECT_EQ(bsf.handle(solve(again, tmpi, res), kNow + 3s).status, 200U);
    EXPECT_FALSE(bsf.session(b_tid, kNow + 3s).has_value()) << "a new key replaces the old one";
    EXPECT_EQ(first(tmpi, kNow + 4s).status, 404U) << "each temporary name is for one time";
}

TEST_F(GbaBootstrapping, AnAnswerCountsOnce) {
    const auto request = solve(first(kImpi), kImpi, res);
    EXPECT_EQ(bsf.handle(request, kNow).status, 200U);
    const auto replay = bsf.handle(request, kNow);
    EXPECT_EQ(replay.status, 401U);
    EXPECT_NE(header(replay, "WWW-Authenticate").find("stale=true"), std::string::npos);
}

TEST_F(GbaBootstrapping, WrongAnswersEnd) {
    auto challenge = first(kImpi);
    for (int i = 0; i < 2; ++i) {
        const auto next = bsf.handle(solve(challenge, kImpi, "a guess"), kNow);
        ASSERT_EQ(next.status, 401U);
        EXPECT_NE(header(next, "WWW-Authenticate"), header(challenge, "WWW-Authenticate"));
        challenge = next;
    }
    const auto last = bsf.handle(solve(challenge, kImpi, "a guess"), kNow);
    EXPECT_EQ(last.status, 403U);
    EXPECT_EQ(header(last, "WWW-Authenticate"), "");
}

TEST_F(GbaBootstrapping, AskingAgainCostsNoVector) {
    const auto one = first(kImpi);
    const auto two = first(kImpi, kNow + 5s);
    EXPECT_EQ(header(one, "WWW-Authenticate"), header(two, "WWW-Authenticate"));
    EXPECT_EQ(hss.asked.size(), 1U);
    first(kImpi, kNow + 61s);
    EXPECT_EQ(hss.asked.size(), 2U) << "the first challenge is over";
}

TEST_F(GbaBootstrapping, ASimThatIsOutOfStepGetsAnotherChallenge) {
    const auto challenge = first(kImpi);
    const auto auts = count_from<14>(0x60);
    const auto text = aka_crypto::eap::base64_encode({auts.begin(), auts.end()});
    const auto next = bsf.handle(solve(challenge, kImpi, "", text), kNow);
    ASSERT_EQ(next.status, 401U);
    ASSERT_TRUE(hss.last_resync.has_value());
    EXPECT_EQ(hss.last_resync->auts, auts);
    EXPECT_EQ(hss.last_resync->rand[15], 1) << "the RAND that the SIM refused";
    EXPECT_EQ(bsf.handle(solve(next, kImpi, res), kNow).status, 200U);

    hss.error = SourceError::ResyncRefused;
    const auto closed = first(kImpi);
    EXPECT_EQ(closed.status, 403U);
}

TEST_F(GbaBootstrapping, TheSettingsOfTheUserDecide) {
    hss.guss = {{"bsfInfo", {{"uiccType", "GBA_U"}, {"lifeTime", 600}}}};
    const auto challenge = first(kImpi);
    EXPECT_EQ(bsf.handle(solve(challenge, kImpi, res), kNow).status, 401U)
        << "the UICC gives the other RES";
    const auto next = first(kImpi);
    const auto done = bsf.handle(solve(next, kImpi, "\1\2\3\4\5\6\7\11"), kNow);
    ASSERT_EQ(done.status, 200U);
    const auto session = bsf.session(between(done.body, "<btid>", "</btid>"), kNow);
    ASSERT_TRUE(session.has_value());
    EXPECT_TRUE(session->gba_u);
    EXPECT_EQ(session->expires, kNow + 10min);
}

TEST_F(GbaBootstrapping, WhatIsNotARequestOfAUe) {
    const auto status = [&](UbRequest request) { return bsf.handle(request, kNow).status; };
    UbRequest request{.method = "GET",
                      .target = "/",
                      .authorization = "Digest username=\"" + kImpi + "\", realm=\"" + kBsf +
                                       "\", nonce=\"\", uri=\"/\", response=\"\"",
                      .user_agent = "",
                      .body = ""};
    auto other = request;
    other.method = "POST";
    EXPECT_EQ(status(other), 405U);
    other = request;
    other.authorization = "";
    EXPECT_EQ(status(other), 400U);
    other.authorization = "Basic YTpi";
    EXPECT_EQ(status(other), 400U);
    other.authorization =
        "Digest username=\"a\", realm=\"bsf.other.example\", nonce=\"\", uri=\"/\"";
    EXPECT_EQ(status(other), 400U);
    other = request;
    other.target = "/other";
    EXPECT_EQ(status(other), 400U);
    EXPECT_EQ(first("nobody@tmpi.bsf.3gppnetwork.org").status, 404U);
    EXPECT_TRUE(hss.asked.empty()) << "none of them reaches the HSS";
    hss.error = SourceError::UnknownUser;
    EXPECT_EQ(status(request), 403U);
    hss.error = SourceError::Unavailable;
    EXPECT_EQ(status(request), 503U);
}

class GbaNaf : public GbaBootstrapping {
protected:
    GbaNaf()
        : service(nafs_of(json::array({json{{"certificate_name", "app"},
                                            {"fqdns", {kFqdn}},
                                            {"gs_ids", {0, 1}},
                                            {"naf_group", "ours"},
                                            {"private_identity", true},
                                            {"push", true}},
                                       json{{"certificate_name", "strict"},
                                            {"fqdns", {kFqdn}},
                                            {"required_gs_ids", {4}}}})),
                  24h,
                  bsf,
                  hss) {
        const auto uss = [](int id, const char* group) {
            json out{{"gsId", id},
                     {"gsType", id},
                     {"ueIds", json::array({json{{"ueId", "user-" + std::to_string(id)}}})}};
            if (group != nullptr) {
                out["nafGroup"] = group;
            }
            return json{{"uss", out}};
        };
        hss.guss = {
            {"ussList",
             json::array({uss(0, "ours"), uss(0, "others"), uss(1, nullptr), uss(2, nullptr)})}};
    }
    static sbi_core::http2::Request from(const std::string& who, const json& body) {
        sbi_core::http2::Request req;
        req.method = "POST";
        req.peer_cert_cn = who;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        return req;
    }
    std::string bootstrap() {
        return between(bsf.handle(solve(first(kImpi), kImpi, res), kNow).body, "<btid>", "</btid>");
    }
    static json ask(const std::string& b_tid) {
        return {{"btId", b_tid},
                {"nafId", {{"nafFqdn", kFqdn}, {"uaSecProtId", kProtocol}}},
                {"gsIds", {0, 1, 2}}};
    }
    static json push_request() {
        return {{"ueId", "999700000000101"},
                {"ueIdType", "PRIVATE"},
                {"uiccAppLabel", ""},
                {"nafId", {{"nafFqdn", kFqdn}, {"uaSecProtId", "0100000005"}}},
                {"ptId", "ptid-1"},
                {"uiccOrMe", "GBA_ME"},
                {"requestedLifeTime", "2026-12-23T06:26:40Z"}};
    }

    NafService service;
};

TEST_F(GbaNaf, GetsTheKeyOfTheUeAndOnlyWhatItMayHave) {
    const auto b_tid = bootstrap();
    const auto resp = service.bootstrapping_info(from("app", ask(b_tid)), kNow + 1min);
    ASSERT_EQ(resp.status, 200) << resp.body;
    const auto got = json::parse(resp.body);
    const auto session = bsf.session(b_tid, kNow).value();
    EXPECT_EQ(got.at("meKeyMaterial"),
              aka_crypto::to_hex(
                  ks_naf(session.ks, session.rand, kImpi, naf_id(kFqdn, kProtocol).value())));
    EXPECT_EQ(got.at("impi"), kImpi);
    EXPECT_EQ(got.at("gbaType"), "3G_GBA");
    EXPECT_FALSE(got.contains("uiccKeyMaterial"));
    ASSERT_EQ(got.at("ussList").size(), 2U) << got.dump();
    EXPECT_EQ(got["ussList"][0]["uss"]["gsId"], 0);
    EXPECT_EQ(got["ussList"][1]["uss"]["gsId"], 1);
    EXPECT_FALSE(got["ussList"][0]["uss"].contains("nafGroup")) << "TS 33.220 4.4.6";

    EXPECT_EQ(service.bootstrapping_info(from("app", ask("x@" + kBsf)), kNow).status, 404);
    EXPECT_EQ(service.bootstrapping_info(from("app", ask(b_tid)), kNow + 1h).status, 404);
    EXPECT_EQ(service.bootstrapping_info(from("someone", ask(b_tid)), kNow).status, 403);
    EXPECT_EQ(service.bootstrapping_info(from("strict", ask(b_tid)), kNow).status, 403)
        << "the user has no settings for the service that this NAF needs";
    auto foreign = ask(b_tid);
    foreign["nafId"]["nafFqdn"] = "bank.example";
    EXPECT_EQ(service.bootstrapping_info(from("app", foreign), kNow).status, 403)
        << "a name that is not its own";
}

TEST_F(GbaNaf, AUiccKeyOnlyForANafThatKnowsOfIt) {
    hss.guss["bsfInfo"] = {{"uiccType", "GBA_U"}};
    const auto b_tid =
        between(bsf.handle(solve(first(kImpi), kImpi, "\1\2\3\4\5\6\7\11"), kNow).body,
                "<btid>",
                "</btid>");
    auto body = ask(b_tid);
    EXPECT_FALSE(json::parse(service.bootstrapping_info(from("app", body), kNow).body)
                     .contains("uiccKeyMaterial"));
    body["gbaUAware"] = true;
    const auto both = json::parse(service.bootstrapping_info(from("app", body), kNow).body);
    EXPECT_NE(both.at("uiccKeyMaterial"), both.at("meKeyMaterial"));
}

TEST_F(GbaNaf, PushesAKeyToAUeThatDidNotAsk) {
    const auto resp = service.push_info(from("app", push_request()), kNow);
    ASSERT_EQ(resp.status, 200) << resp.body;
    EXPECT_EQ(hss.asked.back(), "imsi-999700000000101");
    const auto got = json::parse(resp.body);
    auto av = reference_vector();
    av.rand[15] = 1;
    const auto id = naf_id(kFqdn, "0100000005").value();
    EXPECT_EQ(got.at("meKeyMaterial"), aka_crypto::to_hex(ks_naf(ks_of(av), av.rand, kImpi, id)));
    EXPECT_EQ(got.at("gbaPushInfo"),
              aka_crypto::to_hex(push_info({.uicc_app_label = "",
                                            .gba_u = false,
                                            .naf_id = id,
                                            .key_expiry = kNow + 2h,
                                            .p_tid = "ptid-1"},
                                           av,
                                           kImpi)
                                     .value()));
    EXPECT_FALSE(got.contains("impi")) << "it asked with the private identity";

    const auto refused = [&](const char* who, const char* field, const json& value) {
        auto body = push_request();
        body[field] = value;
        return service.push_info(from(who, body), kNow).status;
    };
    EXPECT_EQ(refused("strict", "ptId", "x"), 403) << "it may not push";
    EXPECT_EQ(refused("app", "requestedLifeTime", "2027-12-23T00:00:00Z"), 403);
    EXPECT_EQ(refused("app", "requestedLifeTime", "2020-12-23T00:00:00Z"), 400);
    EXPECT_EQ(refused("app", "uiccOrMe", "GBA_U"), 403) << "this UICC cannot";
    EXPECT_EQ(refused("app", "auts", std::string(28, '0')), 400) << "without the RAND";

    auto by_number = push_request();
    by_number["ueId"] = "971500000101";
    by_number["ueIdType"] = "PUBLIC";
    by_number["privateIdRequest"] = true;
    const auto known = service.push_info(from("app", by_number), kNow);
    ASSERT_EQ(known.status, 200);
    EXPECT_EQ(hss.asked.back(), "msisdn-971500000101");
    EXPECT_EQ(json::parse(known.body).at("impi"), kImpi);
}

// What the network sees: a connection of a phone, and one of somebody who does not speak HTTP.
TEST(GbaUb, SpeaksHttp11) {
    using boost::asio::ip::tcp;
    const UbListener ub({.address = "127.0.0.1", .port = 0, .idle = 1s}, [](const UbRequest& req) {
        UbResponse out;
        out.status = 401;
        out.headers.emplace_back("WWW-Authenticate", req.authorization);
        out.body = req.method + req.target + req.user_agent;
        return out;
    });
    boost::asio::io_context ioc;
    const auto talk = [&](const std::string& text) {
        tcp::socket socket(ioc);
        socket.connect({boost::asio::ip::make_address("127.0.0.1"), ub.port()});
        boost::system::error_code failed;
        boost::asio::write(socket, boost::asio::buffer(text), failed);
        std::string got;
        boost::asio::read(socket, boost::asio::dynamic_buffer(got), failed); // until it closes
        return got;
    };
    const std::string get = "GET / HTTP/1.1\r\nHost: bsf\r\nUser-Agent: u\r\nAuthorization: d\r\n";
    const auto two = talk(get + "\r\n" + get + "Connection: close\r\n\r\n");
    EXPECT_TRUE(two.starts_with("HTTP/1.1 401 Unauthorized\r\n")) << two;
    EXPECT_NE(two.find("WWW-Authenticate: d\r\n"), std::string::npos) << two;
    EXPECT_NE(two.find("GET/u", two.find("GET/u") + 1), std::string::npos)
        << "two requests on one connection";
    EXPECT_EQ(talk("\x16\x03\x01 not HTTP\r\n\r\n"), "");
    EXPECT_EQ(talk("GET / HTTP/1.1\r\nX: " + std::string(20'000, 'x') + "\r\n\r\n"), "");
    EXPECT_EQ(talk("GET / HT"), "") << "a client that stops is let go";
    EXPECT_FALSE(talk(get + "Connection: close\r\n\r\n").empty());
}

} // namespace
