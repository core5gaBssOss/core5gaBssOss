// ADR-0491: two real SEPP processes -- PLMN A (001/01) and PLMN B (001/02) -- negotiate N32-c with
// TLS security (TS 29.573 5.2.2), and an NF service consumer in PLMN A reaches the real NRF of
// PLMN B through both of them over N32-f (5.3.3, TS 29.500 6.1.4.3.3/6.1.4.3.4), addressing it by
// its inter-PLMN FQDN in 3gpp-Sbi-Target-apiRoot. The NRF's Nnrf_Bootstrapping (unauthenticated
// by design) is the target. Nothing is mocked: the test is only the consumer and a direct N32-f
// client used to show a request without an N32-c context is refused.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <fstream>
#include <iterator>
#include <memory>
#include <regex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;

constexpr const char* kSeppA = "sepp.5gc.mnc001.mcc001.3gppnetwork.org";
constexpr const char* kSeppB = "sepp.5gc.mnc002.mcc001.3gppnetwork.org";
constexpr const char* kNrfB = "https://nrf.5gc.mnc002.mcc001.3gppnetwork.org:7777";

sbi_core::http2::TlsConfig tls(const char* nf) {
    return sbi_core::http2::TlsConfig{
        .cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
        .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// PLMN A's SEPP is config/sepp.json as checked in; PLMN B's is derived from it.
std::string write_config_b(const json& capabilities = json::array({"TLS"})) {
    std::ifstream in(SEPP_CONFIG_TEMPLATE);
    json cfg = json::parse(in);
    cfg["security_capabilities"] = capabilities;
    cfg["port"] = 7822;
    cfg["n32_port"] = 7823;
    cfg["metrics_bind_address"] = "0.0.0.0:9495";
    cfg["fqdn"] = kSeppB;
    cfg["mnc"] = "02";
    // ADR-0529: PLMN B's own certificate, and PLMN A as its N32 trust anchor's PLMN.
    cfg["cert_path"] = "sepp-b/cert.pem";
    cfg["key_path"] = "sepp-b/key.pem";
    cfg["trust_anchors"] =
        json::array({json{{"roots", json::array({"ca/ca.crt"})},
                          {"plmns", json::array({json{{"mcc", "001"}, {"mnc", "01"}}})}}});
    cfg["peers"] = json::array({json{{"fqdn", kSeppA},
                                     {"mcc", "001"},
                                     {"mnc", "01"},
                                     {"n32_api_root", "https://127.0.0.1:7821"},
                                     {"initiate", false}}});
    // The second key serves a target apiRoot without a port (rebuilt from a telescopic FQDN).
    cfg["local_nf_routes"] =
        json{{"nrf.5gc.mnc002.mcc001.3gppnetwork.org:7777", "https://127.0.0.1:7777"},
             {"nrf.5gc.mnc002.mcc001.3gppnetwork.org", "https://127.0.0.1:7777"}};
    const std::string path = std::string(::testing::TempDir()) + "sepp_b.json";
    std::ofstream(path) << cfg.dump(2);
    return path;
}

sbi_core::http2::ClientResponse send_retrying(sbi_core::http2::Client& c,
                                              const sbi_core::http2::ClientRequest& req,
                                              int want_status,
                                              std::chrono::seconds limit) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    sbi_core::http2::ClientResponse last;
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto r = c.send(req); r.has_value()) {
            last = *r;
            if (r->status == want_status) {
                return last;
            }
        }
        std::this_thread::sleep_for(200ms);
    }
    return last;
}

} // namespace

TEST(SeppEndToEnd, AConsumerInPlmnAReachesTheNrfOfPlmnBThroughBothSepps) {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    ::setenv("SEPP_CONFIG_FILE", SEPP_CONFIG_TEMPLATE, 1);
    nf_test::SpawnedProcess sepp_a{SEPP_PATH};
    const auto cfg_b = write_config_b();
    ::setenv("SEPP_CONFIG_FILE", cfg_b.c_str(), 1);
    nf_test::SpawnedProcess sepp_b{SEPP_PATH};
    ::unsetenv("SEPP_CONFIG_FILE");

    // The consumer (an NF of PLMN A) sends to its own SEPP with the target apiRoot in the header.
    sbi_core::http2::Client consumer(tls("hello-nf"));
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = "https://127.0.0.1:7820/bootstrapping";
    req.headers.emplace("3gpp-sbi-target-apiroot", kNrfB);
    // 200 only once SEPP A has negotiated with SEPP B (until then: 504, no N32 context).
    const auto r = send_retrying(consumer, req, 200, 30s);
    ASSERT_EQ(r.status, 200) << r.body;
    const auto body = json::parse(r.body);
    EXPECT_TRUE(body.contains("_links")) << r.body; // the NRF's BootstrappingInfo
    // Both SEPPs relayed the response (TS 29.500 6.10.10.3).
    const auto via = r.headers.find("via");
    ASSERT_NE(via, r.headers.end());
    EXPECT_NE(via->second.find(std::string("SEPP-") + kSeppB), std::string::npos) << via->second;
    EXPECT_NE(via->second.find(std::string("SEPP-") + kSeppA), std::string::npos) << via->second;

    // A target in a PLMN with no N32 context: 504 TARGET_NF_NOT_REACHABLE, originated by SEPP A.
    sbi_core::http2::ClientRequest unknown = req;
    unknown.headers.erase("3gpp-sbi-target-apiroot");
    unknown.headers.emplace("3gpp-sbi-target-apiroot",
                            "https://nrf.5gc.mnc009.mcc001.3gppnetwork.org:7777");
    const auto u = consumer.send(unknown);
    ASSERT_TRUE(u.has_value());
    EXPECT_EQ(u->status, 504);
    EXPECT_EQ(json::parse(u->body).value("cause", ""), "TARGET_NF_NOT_REACHABLE");
    const auto server = u->headers.find("server");
    ASSERT_NE(server, u->headers.end());
    EXPECT_EQ(server->second, std::string("SEPP-") + kSeppA);
}

TEST(SeppEndToEnd, AnN32fRequestFromAPeerWithoutAContextIsRefused) {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    const auto cfg_b = write_config_b();
    ::setenv("SEPP_CONFIG_FILE", cfg_b.c_str(), 1);
    nf_test::SpawnedProcess sepp_b{SEPP_PATH};
    ::unsetenv("SEPP_CONFIG_FILE");

    // No SEPP A runs, so SEPP B holds no N32-c context. A client presenting the SEPP certificate
    // and claiming to be SEPP A goes straight to B's N32-f.
    sbi_core::http2::Client peer(tls("sepp"));
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = "https://127.0.0.1:7823/bootstrapping";
    req.headers.emplace("3gpp-sbi-target-apiroot", kNrfB);
    req.headers.emplace("via", std::string("2.0 SEPP-") + kSeppA);
    const auto r = send_retrying(peer, req, 403, 20s);
    ASSERT_EQ(r.status, 403) << r.body;
    EXPECT_EQ(json::parse(r.body).value("cause", ""), "CONTEXT_NOT_FOUND");

    // ADR-0807 finding 1 (user decision 2026-12-18): an n32f-terminate (N32 Handshake API) naming
    // an N32-f context B never issued is 404 with no cause. CONTEXT_NOT_FOUND is an N32-f cause
    // (TS 29.573 tables 6.2.6.3-1 and 5.3.3.4-1, 403); the Handshake API's table 6.1.6.3-1 has none
    // for this case.
    sbi_core::http2::ClientRequest term;
    term.method = "POST";
    term.url = "https://127.0.0.1:7823/n32c-handshake/v1/n32f-terminate";
    term.headers.emplace("content-type", "application/json");
    term.body = json{{"n32fContextId", "0123456789abcdef"}}.dump();
    const auto t = peer.send(term);
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(t->status, 404) << t->body;
    EXPECT_FALSE(json::parse(t->body).contains("cause")) << t->body;

    // Review fix (TS 29.573 6.1.5.3.2): a client whose certificate does not name the claimed
    // sender cannot negotiate as that SEPP.
    sbi_core::http2::Client impostor(tls("hello-nf"));
    sbi_core::http2::ClientRequest spoof;
    spoof.method = "POST";
    spoof.url = "https://127.0.0.1:7823/n32c-handshake/v1/exchange-capability";
    spoof.headers.emplace("content-type", "application/json");
    spoof.body =
        json{{"sender", kSeppA}, {"supportedSecCapabilityList", json::array({"TLS"})}}.dump();
    // ADR-0529 (TS 33.501 13.1.2): a certificate with no PLMN-ID maps to no trust anchor, so the
    // N32 TLS handshake itself fails -- before any N32-c request is processed.
    const auto sp = impostor.send(spoof);
    EXPECT_FALSE(sp.has_value()) << "an NF certificate was accepted on N32: "
                                 << (sp.has_value() ? sp->body : "");
    // A SEPP certificate of a PLMN that is not in B's trust anchors (B's own, 001/02): refused at
    // the handshake as well.
    sbi_core::http2::Client wrong_plmn(tls("sepp-b"));
    EXPECT_FALSE(wrong_plmn.send(spoof).has_value())
        << "a certificate of a PLMN outside the trust anchors was accepted on N32";

    // An exchange-capability from an unconfigured SEPP is refused NEGOTIATION_NOT_ALLOWED.
    sbi_core::http2::ClientRequest neg;
    neg.method = "POST";
    neg.url = "https://127.0.0.1:7823/n32c-handshake/v1/exchange-capability";
    neg.headers.emplace("content-type", "application/json");
    neg.body = json{{"sender", "sepp.5gc.mnc009.mcc001.3gppnetwork.org"},
                    {"supportedSecCapabilityList", json::array({"TLS"})}}
                   .dump();
    const auto n = peer.send(neg);
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(n->status, 403);
    EXPECT_EQ(json::parse(n->body).value("cause", ""), "NEGOTIATION_NOT_ALLOWED");
}

// ADR-1026 (TS 33.501 5.9.3.2): PLMN A sees no address of PLMN B, can use what it was given, and
// nothing else.
TEST(SeppEndToEnd, ThePartnerSeesNoInternalAddressAndIsLimited) {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    ::setenv("SEPP_CONFIG_FILE", SEPP_CONFIG_TEMPLATE, 1);
    nf_test::SpawnedProcess sepp_a{SEPP_PATH};
    const auto cfg_b = write_config_b();
    std::ifstream in(cfg_b);
    auto cfg = json::parse(in);
    cfg["peers"][0]["allowed_services"] = {"bootstrapping", "nnrf-nfm"};
    cfg["peers"][0]["allowed_services"].push_back("nsmf-pdusession");
    cfg["local_nf_routes"]["smf.5gc.mnc002.mcc001.3gppnetwork.org"] = "https://127.0.0.1:7799";
    cfg["partner_requests_per_second"] = 15;
    std::ofstream(cfg_b) << cfg.dump();
    ::setenv("SEPP_CONFIG_FILE", cfg_b.c_str(), 1);
    nf_test::SpawnedProcess sepp_b{SEPP_PATH};
    ::unsetenv("SEPP_CONFIG_FILE");

    sbi_core::http2::Client consumer(tls("hello-nf"));
    const auto request = [](const std::string& method,
                            const std::string& target,
                            const std::string& path,
                            const std::string& body = "") {
        sbi_core::http2::ClientRequest r;
        r.method = method;
        r.url = "https://127.0.0.1:7820" + path;
        r.headers.emplace("3gpp-sbi-target-apiroot", target);
        if (!body.empty()) {
            r.headers.emplace("content-type", "application/json");
            r.body = body;
        }
        return r;
    };
    // An SMF of PLMN B that answers with its own address, as an SMF does.
    boost::asio::io_context ioc;
    sbi_core::http2::Server smf(ioc, "127.0.0.1", 7799, tls("smf"));
    smf.add_route(
        "POST",
        "/nsmf-pdusession/v1/pdu-sessions",
        [](const sbi_core::http2::Request&) {
            auto a = sbi_core::http2::Response::json(
                201, json{{"hsmfPduSessionUri", "https://127.0.0.1:7799/cb/1"}}.dump());
            a.headers.emplace("location",
                              "https://127.0.0.1:7799/nsmf-pdusession/v1/pdu-sessions/1");
            return a;
        },
        sbi_core::http2::RouteAuth::None);
    std::string notified;
    smf.add_route(
        "POST",
        "/cb/1",
        [&](const sbi_core::http2::Request& q) {
            notified = q.body;
            return sbi_core::http2::Response::json(200, "{}");
        },
        sbi_core::http2::RouteAuth::None);
    smf.start();
    std::jthread smf_thread([&] { ioc.run(); });
    struct Stop {
        boost::asio::io_context& ioc;
        ~Stop() { ioc.stop(); }
    } const stop{ioc};

    ASSERT_EQ(send_retrying(consumer, request("GET", kNrfB, "/bootstrapping"), 200, 30s).status,
              200);
    const auto created = consumer.send(request("POST",
                                               "https://smf.5gc.mnc002.mcc001.3gppnetwork.org",
                                               "/nsmf-pdusession/v1/pdu-sessions",
                                               "{}"));
    ASSERT_TRUE(created.has_value());
    const auto& first = *created;
    ASSERT_EQ(first.status, 201) << first.body;
    const auto location = first.headers.find("location");
    ASSERT_NE(location, first.headers.end());
    EXPECT_FALSE(location->second.contains("127.0.0.1")) << location->second;
    EXPECT_TRUE(location->second.ends_with("/nsmf-pdusession/v1/pdu-sessions/1"));
    EXPECT_FALSE(first.body.contains("127.0.0.1")) << first.body;
    std::smatch link;
    ASSERT_TRUE(std::regex_search(
        first.body,
        link,
        std::regex(
            R"((https://[a-z2-7.]+\.hidden\.5gc\.mnc002\.mcc001\.3gppnetwork\.org)(/[^"]+))")))
        << first.body;

    // The callback works, and the SMF reads its own address again.
    const auto followed =
        consumer.send(request("POST", link[1], link[2], json{{"for", link[0].str()}}.dump()));
    ASSERT_TRUE(followed.has_value());
    EXPECT_EQ(followed->status, 200) << followed->body;
    EXPECT_EQ(json::parse(notified)["for"], "https://127.0.0.1:7799/cb/1");

    // A name that PLMN B did not make leads nowhere.
    auto forged = link[1].str();
    forged[10] = forged[10] == 'a' ? 'b' : 'a';
    const auto nowhere =
        consumer.send(request("POST", forged, "/nsmf-pdusession/v1/pdu-sessions", "{}"));
    ASSERT_TRUE(nowhere.has_value());
    EXPECT_EQ(nowhere->status, 504) << nowhere->body;

    for (const auto& target : {std::string(kNrfB), link[1].str()}) {
        const auto closed = consumer.send(request("GET", target, "/nudm-sdm/v2/imsi-001"));
        ASSERT_TRUE(closed.has_value());
        EXPECT_EQ(closed->status, 403) << closed->body;
        EXPECT_EQ(closed->headers.find("server")->second, std::string("SEPP-") + kSeppB);
    }

    const auto block = consumer.send(
        request("POST", kNrfB, "/nnrf-nfm/v1/subscriptions", R"({"a":{"\u0065ncBlockIndex":1}})"));
    ASSERT_TRUE(block.has_value());
    EXPECT_EQ(block->status, 400) << block->body;
    EXPECT_EQ(block->headers.find("server")->second, std::string("SEPP-") + kSeppA);

    int refused = 0;
    for (int i = 0; i < 60; ++i) {
        const auto r = consumer.send(request("GET", kNrfB, "/bootstrapping"));
        ASSERT_TRUE(r.has_value());
        if (r->status == 429) {
            ++refused;
            EXPECT_EQ(json::parse(r->body).value("cause", ""), "NF_CONGESTION_RISK");
            EXPECT_TRUE(r->headers.contains("retry-after"));
        }
    }
    EXPECT_GT(refused, 0);
    std::this_thread::sleep_for(1s);
    const auto again = consumer.send(request("GET", kNrfB, "/bootstrapping"));
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->status, 200) << again->body;
}

// ADR-0492: the NF asks its SEPP for the telescopic form of PLMN B's NRF (TS 29.573 5.4.2), then
// reaches it as <label>.<SEPP A's FQDN> (TS 29.500 6.1.4.3.2) -- TLS to SEPP A verified against
// the SEPP's wildcard certificate -- and the label maps back (5.4.3).
TEST(SeppEndToEnd, TelescopicFqdnReachesTheNrfOfPlmnB) {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    ::setenv("SEPP_CONFIG_FILE", SEPP_CONFIG_TEMPLATE, 1);
    nf_test::SpawnedProcess sepp_a{SEPP_PATH};
    const auto cfg_b = write_config_b();
    ::setenv("SEPP_CONFIG_FILE", cfg_b.c_str(), 1);
    nf_test::SpawnedProcess sepp_b{SEPP_PATH};
    ::unsetenv("SEPP_CONFIG_FILE");

    sbi_core::http2::Client consumer(tls("hello-nf"));
    sbi_core::http2::ClientRequest map;
    map.method = "GET";
    map.url = "https://127.0.0.1:7820/nsepp-telescopic/v1/mapping?foreign-fqdn="
              "nrf.5gc.mnc002.mcc001.3gppnetwork.org";
    const auto m = send_retrying(consumer, map, 200, 20s);
    ASSERT_EQ(m.status, 200) << m.body;
    const auto mapping = json::parse(m.body);
    const std::string label = mapping.at("telescopicLabel");
    EXPECT_EQ(mapping.at("seppDomain"), kSeppA);
    const std::string telescopic = label + "." + kSeppA;

    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = "https://" + telescopic + ":7820/bootstrapping";
    req.resolve = {telescopic + ":7820:127.0.0.1"}; // the lab's stand-in for DNS
    const auto r = send_retrying(consumer, req, 200, 30s);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(json::parse(r.body).contains("_links")) << r.body;
    const auto via = r.headers.find("via");
    ASSERT_NE(via, r.headers.end());
    EXPECT_NE(via->second.find(std::string("SEPP-") + kSeppB), std::string::npos) << via->second;

    sbi_core::http2::ClientRequest back = map;
    back.url = "https://127.0.0.1:7820/nsepp-telescopic/v1/mapping?telescopic-label=" + label;
    const auto b = consumer.send(back);
    ASSERT_TRUE(b.has_value());
    ASSERT_EQ(b->status, 200) << b->body;
    EXPECT_EQ(json::parse(b->body).at("foreignFqdn"), "nrf.5gc.mnc002.mcc001.3gppnetwork.org");

    // A label this SEPP never handed out.
    sbi_core::http2::ClientRequest unknown = req;
    const std::string bogus = std::string("tel-0000000000000000.") + kSeppA;
    unknown.url = "https://" + bogus + ":7820/bootstrapping";
    unknown.resolve = {bogus + ":7820:127.0.0.1"};
    const auto u = consumer.send(unknown);
    ASSERT_TRUE(u.has_value());
    EXPECT_EQ(u->status, 404);
    EXPECT_EQ(json::parse(u->body).value("cause", ""), "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}

// ADR-0493: with PRINS preferred at both SEPPs, 5.2.2 selects PRINS and 5.2.3 runs: each SEPP
// exports the N32-f master key from the same N32-c TLS connection (the one carrying the cipher
// suite exchange) -- the two logged key fingerprints must be equal -- the context ids are swapped
// between them, and SEPP A's shutdown terminates the context at SEPP B (5.2.4).
TEST(SeppEndToEnd, PrinsAgreesOnOneKeyAndForwardsJoseProtected) {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    const std::string log_a = std::string(::testing::TempDir()) + "sepp_a_prins.log";
    const std::string log_b = std::string(::testing::TempDir()) + "sepp_b_prins.log";
    std::string cfg_a;
    {
        std::ifstream in(SEPP_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["security_capabilities"] = json::array({"PRINS", "TLS"});
        cfg_a = std::string(::testing::TempDir()) + "sepp_a_prins.json";
        std::ofstream(cfg_a) << cfg.dump(2);
    }
    const auto cfg_b = write_config_b(json::array({"PRINS", "TLS"}));
    ::setenv("SEPP_CONFIG_FILE", cfg_b.c_str(), 1);
    auto sepp_b = std::make_unique<nf_test::SpawnedProcess>(SEPP_PATH, log_b.c_str());
    ::setenv("SEPP_CONFIG_FILE", cfg_a.c_str(), 1);
    auto sepp_a = std::make_unique<nf_test::SpawnedProcess>(SEPP_PATH, log_a.c_str());
    ::unsetenv("SEPP_CONFIG_FILE");

    const auto read = [](const std::string& path) {
        std::ifstream in(path);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    // "PRINS N32-f context with <peer>: local <id> peer <id> <cipher> master <fingerprint>"
    const std::regex line(R"(PRINS N32-f context with (\S+): local ([0-9a-f]{16}) peer )"
                          R"(([0-9a-f]{16}) (\S+) master ([0-9a-f]{8}))");
    std::smatch ma;
    std::smatch mb;
    std::string a;
    std::string b;
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (std::chrono::steady_clock::now() < deadline) {
        a = read(log_a);
        b = read(log_b);
        if (std::regex_search(a, ma, line) && std::regex_search(b, mb, line)) {
            break;
        }
        std::this_thread::sleep_for(200ms);
    }
    ASSERT_FALSE(ma.empty()) << a;
    ASSERT_FALSE(mb.empty()) << b;
    EXPECT_EQ(ma[1].str(), kSeppB);
    EXPECT_EQ(mb[1].str(), kSeppA);
    EXPECT_EQ(ma[2].str(), mb[3].str()); // A's own id is B's peer id
    EXPECT_EQ(ma[3].str(), mb[2].str()); // and vice versa
    EXPECT_EQ(ma[4].str(), "A128GCM");
    EXPECT_EQ(mb[4].str(), "A128GCM");
    EXPECT_EQ(ma[5].str(), mb[5].str()) << "the two SEPPs exported different master keys";
    EXPECT_NE(a.find("N32 context with " + std::string(kSeppB) + " (PRINS"), std::string::npos);

    // ADR-0494: the consumer's request crosses N32-f JOSE-protected (A128GCM) and PLMN B's real
    // NRF answers; the Authorization header travels encrypted (TS 33.501 5.9.3.3).
    sbi_core::http2::Client consumer(tls("hello-nf"));
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = "https://127.0.0.1:7820/bootstrapping";
    req.headers.emplace("3gpp-sbi-target-apiroot", kNrfB);
    req.headers.emplace("authorization", "Bearer opaque-lab-token");
    const auto r = send_retrying(consumer, req, 200, 20s);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(json::parse(r.body).contains("_links")) << r.body;
    const auto via = r.headers.find("via");
    ASSERT_NE(via, r.headers.end());
    EXPECT_NE(via->second.find(std::string("SEPP-") + kSeppB), std::string::npos) << via->second;

    // 5.3.2.1 step 6: a token whose consumer PLMN is not PLMN A is refused by SEPP B.
    const auto b64 = [](const std::string& s) {
        static constexpr char kA[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string out;
        std::size_t i = 0;
        for (; i + 2 < s.size(); i += 3) {
            const unsigned n = (static_cast<unsigned char>(s[i]) << 16) |
                               (static_cast<unsigned char>(s[i + 1]) << 8) |
                               static_cast<unsigned char>(s[i + 2]);
            out += {kA[(n >> 18) & 63], kA[(n >> 12) & 63], kA[(n >> 6) & 63], kA[n & 63]};
        }
        if (s.size() - i == 1) {
            const unsigned n = static_cast<unsigned char>(s[i]) << 16;
            out += {kA[(n >> 18) & 63], kA[(n >> 12) & 63]};
        } else if (s.size() - i == 2) {
            const unsigned n = (static_cast<unsigned char>(s[i]) << 16) |
                               (static_cast<unsigned char>(s[i + 1]) << 8);
            out += {kA[(n >> 18) & 63], kA[(n >> 12) & 63], kA[(n >> 6) & 63]};
        }
        return out;
    };
    sbi_core::http2::ClientRequest foreign = req;
    foreign.headers.erase("authorization");
    foreign.headers.emplace(
        "authorization",
        "Bearer " + b64(R"({"alg":"ES256"})") + "." +
            b64(R"({"consumerPlmnId":{"mcc":"001","mnc":"09"},"scope":"nnrf-disc"})") + ".c2ln");
    const auto f = consumer.send(foreign);
    ASSERT_TRUE(f.has_value());
    EXPECT_EQ(f->status, 403) << f->body;
    EXPECT_EQ(json::parse(f->body).value("cause", ""), "PLMNID_MISMATCH") << f->body;

    sepp_a.reset(); // SIGTERM: A terminates its PRINS context at B
    const auto stop_deadline = std::chrono::steady_clock::now() + 10s;
    while (std::chrono::steady_clock::now() < stop_deadline &&
           read(log_b).find("terminated by the peer") == std::string::npos) {
        std::this_thread::sleep_for(200ms);
    }
    EXPECT_NE(read(log_b).find("PRINS N32-f context " + mb[2].str() + " with " +
                               std::string(kSeppA) + " terminated by the peer"),
              std::string::npos)
        << read(log_b);
}

// ADR-0610 (TS 29.500 table 5.2.7.2-1 NOTE 1): a SEPP answer with a NOTE 1 cause names the IE,
// header or query parameter in invalidParams[].param, in the encodings of TS29571_CommonData.yaml
// InvalidParam.param. SEPP B alone: its SBI port (7822) for the NF-side and telescopic sites, its
// N32 port (7823) for N32-c and N32-f over TLS.
namespace {

std::vector<std::string> invalid_param_names(const std::string& body) {
    std::vector<std::string> out;
    const auto j = json::parse(body);
    for (const auto& p : j.value("invalidParams", json::array())) {
        out.push_back(p.at("param").get<std::string>());
    }
    return out;
}

} // namespace

TEST(SeppEndToEnd, Note1ErrorsNameTheInvalidParam) {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    const auto cfg_b = write_config_b();
    ::setenv("SEPP_CONFIG_FILE", cfg_b.c_str(), 1);
    nf_test::SpawnedProcess sepp_b{SEPP_PATH};
    ::unsetenv("SEPP_CONFIG_FILE");
    using Names = std::vector<std::string>;

    // NF side: no telescopic FQDN and no 3gpp-Sbi-Target-apiRoot -> MANDATORY_IE_MISSING.
    sbi_core::http2::Client consumer(tls("hello-nf"));
    sbi_core::http2::ClientRequest nf_req;
    nf_req.method = "GET";
    nf_req.url = "https://127.0.0.1:7822/bootstrapping";
    const auto missing = send_retrying(consumer, nf_req, 400, 20s);
    ASSERT_EQ(missing.status, 400) << missing.body;
    EXPECT_EQ(json::parse(missing.body).value("cause", ""), "MANDATORY_IE_MISSING");
    EXPECT_EQ(invalid_param_names(missing.body), Names{"header 3gpp-Sbi-Target-apiRoot"})
        << missing.body;

    // NF side: a target in SEPP B's own PLMN -> MANDATORY_IE_INCORRECT.
    auto own = nf_req;
    own.headers.emplace("3gpp-sbi-target-apiroot", kNrfB);
    const auto o = consumer.send(own);
    ASSERT_TRUE(o.has_value());
    ASSERT_EQ(o->status, 400) << o->body;
    EXPECT_EQ(json::parse(o->body).value("cause", ""), "MANDATORY_IE_INCORRECT");
    EXPECT_EQ(invalid_param_names(o->body), Names{"header 3gpp-Sbi-Target-apiRoot"}) << o->body;

    // Telescopic mapping: neither query parameter, both, and a foreign-fqdn of this PLMN.
    sbi_core::http2::ClientRequest map;
    map.method = "GET";
    const std::vector<std::pair<std::string, Names>> queries{
        {"", Names{"query foreign-fqdn", "query telescopic-label"}},
        {"?foreign-fqdn=nrf.5gc.mnc001.mcc001.3gppnetwork.org&telescopic-label=tel-0",
         Names{"query foreign-fqdn", "query telescopic-label"}},
        {"?foreign-fqdn=nrf.5gc.mnc002.mcc001.3gppnetwork.org", Names{"query foreign-fqdn"}},
    };
    for (const auto& [query, want] : queries) {
        map.url = "https://127.0.0.1:7822/nsepp-telescopic/v1/mapping" + query;
        const auto m = consumer.send(map);
        ASSERT_TRUE(m.has_value()) << query;
        ASSERT_EQ(m->status, 400) << query << " " << m->body;
        EXPECT_EQ(json::parse(m->body).value("cause", ""), "INVALID_QUERY_PARAM") << query;
        EXPECT_EQ(invalid_param_names(m->body), want) << query << " " << m->body;
    }

    // N32-c exchange-capability from SEPP A (its certificate) with an incorrect optional IE.
    sbi_core::http2::Client peer(tls("sepp"));
    sbi_core::http2::ClientRequest neg;
    neg.method = "POST";
    neg.url = "https://127.0.0.1:7823/n32c-handshake/v1/exchange-capability";
    neg.headers.emplace("content-type", "application/json");
    const json good{{"sender", kSeppA}, {"supportedSecCapabilityList", json::array({"TLS"})}};
    auto wrong_plmn = good;
    wrong_plmn["targetPlmnId"] = json{{"mcc", "001"}, {"mnc", "09"}};
    auto bad_id = good;
    bad_id["n32HandshakeId"] = "xyz";
    const std::vector<std::pair<json, std::string>> refusals{{wrong_plmn, "/targetPlmnId"},
                                                             {bad_id, "/n32HandshakeId"}};
    for (const auto& [body, want] : refusals) {
        neg.body = body.dump();
        const auto n = peer.send(neg);
        ASSERT_TRUE(n.has_value());
        ASSERT_EQ(n->status, 400) << n->body;
        EXPECT_EQ(json::parse(n->body).value("cause", ""), "OPTIONAL_IE_INCORRECT");
        EXPECT_EQ(invalid_param_names(n->body), Names{want}) << n->body;
    }

    // A valid negotiation creates the N32-c context; then N32-f over TLS without, and with a
    // wrong, 3gpp-Sbi-Target-apiRoot.
    neg.body = good.dump();
    const auto ok = peer.send(neg);
    ASSERT_TRUE(ok.has_value());
    ASSERT_EQ(ok->status, 200) << ok->body;
    sbi_core::http2::ClientRequest fwd;
    fwd.method = "GET";
    fwd.url = "https://127.0.0.1:7823/bootstrapping";
    fwd.headers.emplace("via", std::string("2.0 SEPP-") + kSeppA);
    const auto f = peer.send(fwd);
    ASSERT_TRUE(f.has_value());
    ASSERT_EQ(f->status, 400) << f->body;
    EXPECT_EQ(json::parse(f->body).value("cause", ""), "MANDATORY_IE_MISSING");
    EXPECT_EQ(invalid_param_names(f->body), Names{"header 3gpp-Sbi-Target-apiRoot"}) << f->body;
    fwd.headers.emplace("3gpp-sbi-target-apiroot",
                        "https://nrf.5gc.mnc009.mcc001.3gppnetwork.org:7777");
    const auto w = peer.send(fwd);
    ASSERT_TRUE(w.has_value());
    ASSERT_EQ(w->status, 400) << w->body;
    EXPECT_EQ(json::parse(w->body).value("cause", ""), "MANDATORY_IE_INCORRECT");
    EXPECT_EQ(invalid_param_names(w->body), Names{"header 3gpp-Sbi-Target-apiRoot"}) << w->body;
}
