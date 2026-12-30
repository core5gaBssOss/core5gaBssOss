// ADR-1026: the SEPP hides the topology, limits the rate, and refuses "encBlockIndex"
// (TS 33.501 5.9.3.2).
#include "topology.hpp"

#include <gtest/gtest.h>

namespace {
using json = nlohmann::json;
const std::string kDomain = "5gc.mnc001.mcc001.3gppnetwork.org";
sepp::TopologyHider hider(char key = 'k') {
    return {std::string(64, key), kDomain, "sepp." + kDomain, {"svc.cluster.local"}};
}
std::string host(const std::string& uri) {
    return uri.substr(8, uri.find('/', 8) - 8);
}

TEST(SeppTopology, OnlyInternalAddressesAreHidden) {
    const auto h = hider();
    for (const auto* a : {"10.0.0.7:7779",
                          "[fd00::7]:7779",
                          "smf:7779",
                          "amf.5gc.svc.cluster.local:1",
                          "nrf.5gc.mnc001.mcc001.3gppnetwork.org"}) {
        EXPECT_TRUE(h.internal(a)) << a;
    }
    for (const auto* a : {"amf.5gc.mnc002.mcc001.3gppnetwork.org",
                          "shop.example.com",
                          "sepp.5gc.mnc001.mcc001.3gppnetwork.org",
                          "abc.sepp.5gc.mnc001.mcc001.3gppnetwork.org"}) {
        EXPECT_FALSE(h.internal(a)) << a;
    }
}

TEST(SeppTopology, AHiddenAddressComesBackAndNobodyElseCanMakeOne) {
    const auto h = hider();
    const auto uri = h.hide_uri("https://10.0.0.7:7779/nsmf-pdusession/v1/x?a=b");
    EXPECT_FALSE(uri.contains("10.0.0.7")) << uri;
    EXPECT_TRUE(uri.ends_with(".hidden." + kDomain + "/nsmf-pdusession/v1/x?a=b")) << uri;
    EXPECT_EQ(h.reveal_uri(uri), "https://10.0.0.7:7779/nsmf-pdusession/v1/x?a=b");
    EXPECT_EQ(h.hide_uri(uri), uri); // not twice
    EXPECT_EQ(hider('x').reveal(host(uri)), std::nullopt);
    auto changed = host(uri);
    changed[3] = changed[3] == 'a' ? 'b' : 'a';
    EXPECT_EQ(h.reveal(changed), std::nullopt);
    EXPECT_EQ(h.reveal("aa.hidden." + kDomain), std::nullopt);
    EXPECT_EQ(*h.reveal(h.hide("smf:80", false)), "http://smf:80");
}

TEST(SeppTopology, NamesFitIntoDns) {
    const auto h = hider();
    const auto longest = h.hide(std::string(95, 'a') + ":7779");
    EXPECT_LE(longest.size(), 253U);
    std::size_t label = 0;
    for (const char c : longest) {
        label = c == '.' ? 0 : label + 1;
        ASSERT_LE(label, 63U);
    }
    EXPECT_EQ(*h.reveal(longest), "https://" + std::string(95, 'a') + ":7779");
    const auto too_long = h.hide(std::string(101, 'a'));
    EXPECT_FALSE(too_long.contains("aaa"));
    EXPECT_EQ(h.reveal(too_long), std::nullopt);
}

TEST(SeppTopology, TheUrisOfABodyAreHiddenAndTheRestStays) {
    const auto h = hider();
    const json body = {{"supi", "imsi-001010000000001"},
                       {"vsmfPduSessionUri", "https://10.0.0.7:7779/v1/a"},
                       {"list", {{{"notifUri", "https://amf:7778/cb"}}}},
                       {"ueIpv4Address", "10.45.0.2"},
                       {"theirs", "https://smf.5gc.mnc002.mcc001.3gppnetwork.org/x"}};
    const auto out = json::parse(h.hide_body(body.dump(), "application/json"));
    EXPECT_FALSE(out["vsmfPduSessionUri"].get<std::string>().contains("10.0.0.7"));
    EXPECT_FALSE(out["list"][0]["notifUri"].get<std::string>().contains("amf"));
    EXPECT_EQ(out["supi"], body["supi"]);
    EXPECT_EQ(out["ueIpv4Address"], body["ueIpv4Address"]);
    EXPECT_EQ(out["theirs"], body["theirs"]);
    EXPECT_EQ(json::parse(h.reveal_body(out.dump(), "application/json")), body);
    // Nothing to change: the same octets.
    EXPECT_EQ(h.hide_body("{ \"a\" : 1 }", "application/json"), "{ \"a\" : 1 }");
    EXPECT_EQ(h.hide_body("not json https://amf", "application/json"), "not json https://amf");
}

TEST(SeppTopology, NfProfilesOfADiscoveryKeepNoAddress) {
    const auto h = hider();
    const json result = {
        {"validityPeriod", 100},
        {"nfInstances",
         {{{"nfInstanceId", "a"},
           {"nfType", "SMF"},
           {"ipv4Addresses", {"10.0.0.7"}},
           {"nfServices",
            {{{"serviceInstanceId", "1"}, {"ipEndPoints", {{{"port", 7779}}}}},
             {{"serviceInstanceId", "2"},
              {"ipEndPoints", {{{"ipv4Address", "10.0.0.8"}, {"port", 7780}}}}}}}}}}};
    const auto text = h.hide_body(result.dump(), "application/json");
    EXPECT_FALSE(text.contains("10.0.0.")) << text;
    const auto profile = json::parse(text)["nfInstances"][0];
    EXPECT_EQ(*h.reveal(profile["fqdn"].get<std::string>()), "https://10.0.0.7");
    EXPECT_EQ(*h.reveal(profile["nfServices"][0]["fqdn"].get<std::string>()),
              "https://10.0.0.7:7779");
    EXPECT_EQ(*h.reveal(profile["nfServices"][1]["fqdn"].get<std::string>()),
              "https://10.0.0.8:7780");
    EXPECT_FALSE(profile.contains("ipv4Addresses"));
}

TEST(SeppTopology, TheJsonPartOfAMultipartMessageIsHidden) {
    const auto h = hider();
    const std::string type = "multipart/related; boundary=\"b1\"";
    const std::string n1("\x2e\x01\r\n\x00\xc1", 6);
    const std::string body = "--b1\r\nContent-Type: application/json\r\n\r\n"
                             "{\"smContextStatusUri\":\"https://amf:7778/s\"}\r\n--b1\r\n"
                             "Content-Type: application/vnd.3gpp.5gnas\r\nContent-Id: n1\r\n\r\n" +
                             n1 + "\r\n--b1--\r\n";
    const auto out = h.hide_body(body, type);
    EXPECT_FALSE(out.contains("amf:7778"));
    EXPECT_TRUE(out.contains(n1 + "\r\n--b1--\r\n"));
    EXPECT_EQ(h.reveal_body(out, type), body);
    EXPECT_EQ(h.hide_body(body.substr(0, 60), type), body.substr(0, 60)); // cut off: as it is
}

TEST(SeppTopology, EncBlockIndexIsFoundInEveryEncoding) {
    EXPECT_TRUE(sepp::has_enc_block_index(R"({"a":[{"encBlockIndex":0}]})", "application/json"));
    EXPECT_TRUE(
        sepp::has_enc_block_index(R"({"\u0065ncBlockIndex":0})", "application/problem+json"));
    EXPECT_TRUE(sepp::has_enc_block_index(
        "--b\r\nContent-Type: application/json\r\n\r\n{\"encBlockIndex\":1}\r\n--b--",
        "multipart/related; boundary=b"));
    EXPECT_FALSE(sepp::has_enc_block_index(R"({"a":"encBlockIndex"})", "application/json"));
}

TEST(SeppTopology, APartnerHasSoManyRequestsASecond) {
    sepp::RateLimiter limiter(2);
    const auto t = sepp::RateLimiter::Clock::now();
    EXPECT_TRUE(limiter.allow("a", t));
    EXPECT_TRUE(limiter.allow("a", t));
    EXPECT_FALSE(limiter.allow("a", t));
    EXPECT_TRUE(limiter.allow("b", t)); // its own
    EXPECT_TRUE(limiter.allow("a", t + std::chrono::milliseconds(500)));
    EXPECT_FALSE(limiter.allow("a", t + std::chrono::milliseconds(500)));
    limiter.set(0); // ADR-1029: while it runs
    EXPECT_TRUE(limiter.allow("a", t + std::chrono::milliseconds(500)));
    limiter.set(1);
    EXPECT_TRUE(limiter.allow("a", t + std::chrono::milliseconds(500)));
    EXPECT_FALSE(limiter.allow("a", t + std::chrono::milliseconds(500)));
    sepp::RateLimiter none(0);
    EXPECT_TRUE(none.allow("a", t) && none.allow("a", t));
    EXPECT_EQ(sepp::api_name("/nudm-sdm/v2/imsi-1?x=1"), "nudm-sdm");
    EXPECT_EQ(sepp::api_name("/"), "");
    EXPECT_TRUE(sepp::is_service_name("nudm-sdm") && sepp::is_service_name("oauth2"));
    EXPECT_FALSE(sepp::is_service_name("nsmf-callback") || sepp::is_service_name("cb"));
}
} // namespace
